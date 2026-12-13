package com.psobb.port;

import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.util.TypedValue;
import android.view.Display;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.CompoundButton;
import android.widget.LinearLayout;
import android.widget.PopupWindow;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;

// The settings overlay: a small floating gear button and the panel it opens (also opened by holding
// Select and pressing Start). Both are popup windows of their own: a NativeActivity hands every
// touch on its own window straight to the game, so views inside it never receive taps. The panel
// window takes focus, so a controller's d-pad and A button work in it and Back closes it.
//
// Values are saved here (SharedPreferences) and pushed to the game as they change; on start every
// saved value is pushed once. A value never saved keeps the game's default (or its environment
// variable from env.txt).
final class SettingsOverlay {
    private final Activity act;
    private final Context ui;   // the activity's theme is the old fullscreen one: widgets use the device's own
    private final SharedPreferences prefs;
    private PopupWindow gear, panel;
    private int gearX, gearY;

    SettingsOverlay(Activity a) {
        act = a;
        ui = new android.view.ContextThemeWrapper(a, android.R.style.Theme_DeviceDefault);
        prefs = a.getSharedPreferences("settings", Context.MODE_PRIVATE);
    }

    // ---- values
    private static final String[] KEYS = {"turn_speed", "tilt_speed", "invert_x", "invert_y", "auto_camera", "fps", "aniso", "hud_wide"};
    void pushSaved() {
        for (String k : KEYS) if (prefs.contains(k)) PsoActivity.nativeSetting(k, prefs.getFloat(k, 0));
        applyRefreshRate(get("fps"));
    }
    private float get(String k) { return prefs.contains(k) ? prefs.getFloat(k, 0) : PsoActivity.nativeGetSetting(k); }
    private void set(String k, float v) {
        prefs.edit().putFloat(k, v).apply();
        PsoActivity.nativeSetting(k, v);
        if (k.equals("fps")) applyRefreshRate(v);
    }
    // 120 frames a second needs the display at 120 Hz; otherwise ask for 60 (smooth pacing for 30 and 60).
    private void applyRefreshRate(float fps) {
        Display d = act.getWindow().getDecorView().getDisplay();
        if (d == null) d = act.getWindowManager().getDefaultDisplay();
        Display.Mode cur = d.getMode(), best = null;
        float want = fps >= 120 ? 120 : 60;
        for (Display.Mode m : d.getSupportedModes()) {
            if (m.getPhysicalWidth() != cur.getPhysicalWidth() || m.getPhysicalHeight() != cur.getPhysicalHeight()) continue;
            if (best == null || Math.abs(m.getRefreshRate() - want) < Math.abs(best.getRefreshRate() - want)) best = m;
        }
        if (best == null) return;
        WindowManager.LayoutParams lp = act.getWindow().getAttributes();
        lp.preferredDisplayModeId = best.getModeId();
        act.getWindow().setAttributes(lp);
    }

    // ---- the floating button
    void showGear() {
        if (gear != null || !prefs.getBoolean("show_button", true)) return;
        View root = act.getWindow().getDecorView();
        if (root.getWindowToken() == null) return;
        TextView b = new TextView(ui);
        b.setText("⚙");
        b.setTextColor(0xE6FFFFFF);
        b.setTextSize(TypedValue.COMPLEX_UNIT_DIP, 22);
        b.setGravity(Gravity.CENTER);
        GradientDrawable bg = new GradientDrawable();
        bg.setShape(GradientDrawable.OVAL);
        bg.setColor(0x66000000);
        bg.setStroke(dp(1), 0x55FFFFFF);
        b.setBackground(bg);
        int size = dp(40);
        gear = new PopupWindow(b, size, size, false);
        gear.setTouchModal(false);          // touches outside the button go to the game
        gear.setClippingEnabled(false);
        gearX = prefs.getInt("gear_x", root.getWidth() - size - dp(12));
        gearY = prefs.getInt("gear_y", dp(12));
        final int slop = ViewConfiguration.get(act).getScaledTouchSlop();
        b.setOnTouchListener(new View.OnTouchListener() {
            float sx, sy; int ox, oy; boolean moved;
            @Override public boolean onTouch(View v, MotionEvent e) {
                switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN: sx = e.getRawX(); sy = e.getRawY(); ox = gearX; oy = gearY; moved = false; return true;
                case MotionEvent.ACTION_MOVE:
                    float dx = e.getRawX() - sx, dy = e.getRawY() - sy;
                    if (Math.abs(dx) > slop || Math.abs(dy) > slop) moved = true;
                    if (moved) { gearX = ox + (int) dx; gearY = oy + (int) dy; gear.update(gearX, gearY, -1, -1); }
                    return true;
                case MotionEvent.ACTION_UP:
                    if (moved) prefs.edit().putInt("gear_x", gearX).putInt("gear_y", gearY).apply();
                    else openPanel();
                    return true;
                }
                return false;
            }
        });
        gear.showAtLocation(root, Gravity.TOP | Gravity.START, gearX, gearY);
    }
    private void hideGear() { if (gear != null) { gear.dismiss(); gear = null; } }

    // ---- the panel
    void openPanel() {
        if (panel != null) { panel.dismiss(); return; }
        View root = act.getWindow().getDecorView();
        if (root.getWindowToken() == null) return;
        Context c = ui;
        LinearLayout list = new LinearLayout(c);
        list.setOrientation(LinearLayout.VERTICAL);
        list.setPadding(dp(20), dp(14), dp(20), dp(14));

        title(list, "Settings");
        header(list, "Camera");
        slider(list, "Turn speed", "turn_speed", 0.25f, 3f, 0.05f, "x");
        slider(list, "Tilt speed", "tilt_speed", 0.25f, 3f, 0.05f, "x");
        toggle(list, "Invert left/right", "invert_x");
        toggle(list, "Invert up/down", "invert_y");
        toggle(list, "Auto camera (swing behind while walking)", "auto_camera");
        header(list, "Display");
        choice(list, "Frame rate", "fps", new String[]{"30", "60", "120"}, new float[]{30, 60, 120});
        note(list, "120 switches the screen to 120 Hz and uses more battery.");
        header(list, "Graphics");
        toggle(list, "Status panel at the screen edge (widescreen HUD)", "hud_wide");
        choice(list, "Texture filtering", "aniso", new String[]{"Off", "2x", "4x", "8x", "16x"}, new float[]{1, 2, 4, 8, 16});
        header(list, "Overlay");
        Switch sb = new Switch(c);
        sb.setText("Show floating button (Select + Start always opens this)");
        styleText(sb, 15);
        sb.setChecked(prefs.getBoolean("show_button", true));
        sb.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(CompoundButton b, boolean on) {
                prefs.edit().putBoolean("show_button", on).apply();
                if (on) showGear(); else hideGear();
            }
        });
        list.addView(sb, rowParams());
        Button close = new Button(c);
        close.setText("Close");
        close.setOnClickListener(new View.OnClickListener() { @Override public void onClick(View v) { if (panel != null) panel.dismiss(); } });
        LinearLayout.LayoutParams cp = rowParams(); cp.topMargin = dp(12);
        list.addView(close, cp);

        ScrollView scroll = new ScrollView(c);
        scroll.addView(list);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xEE141A22);
        bg.setCornerRadius(dp(14));
        bg.setStroke(dp(1), 0x4483C8FF);
        scroll.setBackground(bg);

        int w = Math.min(root.getWidth() - dp(40), dp(560)), h = root.getHeight() - dp(40);
        panel = new PopupWindow(scroll, w, h, true);
        panel.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));   // lets Back and outside taps close it
        panel.setOutsideTouchable(true);
        panel.setOnDismissListener(new PopupWindow.OnDismissListener() { @Override public void onDismiss() { panel = null; } });
        panel.showAtLocation(root, Gravity.CENTER, 0, 0);
        close.requestFocus();
    }

    // ---- rows
    private void title(LinearLayout l, String s) { TextView t = text(s, 20); t.setTypeface(null, android.graphics.Typeface.BOLD); l.addView(t, rowParams()); }
    private void header(LinearLayout l, String s) {
        TextView t = text(s.toUpperCase(), 13); t.setTextColor(0xFF83C8FF);
        LinearLayout.LayoutParams p = rowParams(); p.topMargin = dp(16); l.addView(t, p);
    }
    private void note(LinearLayout l, String s) { TextView t = text(s, 12); t.setTextColor(0xFF9AA4B0); l.addView(t, rowParams()); }
    private void slider(LinearLayout l, final String label, final String key, final float lo, float hi, final float step, final String unit) {
        final TextView t = text("", 15);
        l.addView(t, rowParams());
        SeekBar s = new SeekBar(ui);
        s.setMax(Math.round((hi - lo) / step));
        float v = get(key);
        s.setProgress(Math.round((v - lo) / step));
        t.setText(label + ": " + fmt(v) + unit);
        s.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar b, int p, boolean user) {
                float v = lo + p * step;
                t.setText(label + ": " + fmt(v) + unit);
                if (user) set(key, v);
            }
            @Override public void onStartTrackingTouch(SeekBar b) {}
            @Override public void onStopTrackingTouch(SeekBar b) {}
        });
        l.addView(s, rowParams());
    }
    private void toggle(LinearLayout l, String label, final String key) {
        Switch s = new Switch(ui);
        s.setText(label);
        styleText(s, 15);
        s.setChecked(get(key) != 0);
        s.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(CompoundButton b, boolean on) { set(key, on ? 1 : 0); }
        });
        l.addView(s, rowParams());
    }
    private void choice(LinearLayout l, String label, final String key, String[] names, final float[] vals) {
        l.addView(text(label, 15), rowParams());
        RadioGroup g = new RadioGroup(ui);
        g.setOrientation(RadioGroup.HORIZONTAL);
        float cur = get(key);
        int best = 0;
        for (int i = 0; i < vals.length; i++) if (Math.abs(vals[i] - cur) < Math.abs(vals[best] - cur)) best = i;
        for (int i = 0; i < names.length; i++) {
            RadioButton r = new RadioButton(ui);
            r.setId(View.generateViewId());
            r.setText(names[i]);
            styleText(r, 15);
            r.setTag(vals[i]);
            g.addView(r, new RadioGroup.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            if (i == best) r.setChecked(true);
        }
        g.setOnCheckedChangeListener(new RadioGroup.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(RadioGroup g, int id) {
                View r = g.findViewById(id);
                if (r != null && ((RadioButton) r).isChecked()) set(key, (Float) r.getTag());
            }
        });
        l.addView(g, rowParams());
    }

    private TextView text(String s, int sp) { TextView t = new TextView(ui); t.setText(s); styleText(t, sp); return t; }
    private void styleText(TextView t, int sp) { t.setTextColor(0xFFE8EEF4); t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp); }
    private LinearLayout.LayoutParams rowParams() {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.topMargin = dp(4);
        return p;
    }
    private static String fmt(float v) { return String.format(java.util.Locale.US, "%.2f", v); }
    private int dp(int v) { return Math.round(v * act.getResources().getDisplayMetrics().density); }
}
