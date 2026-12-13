package com.psobb.port;

import android.app.NativeActivity;
import android.content.Context;
import android.os.Bundle;
import android.text.InputType;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;

// NativeActivity plus a text sink: soft keyboards (Gboard etc.) deliver text only through an
// InputConnection, never as key events to a NativeActivity window, so this view receives it and
// hands it to the game as typed characters. It also reports the keyboard height so the game picture
// can move above it.
public class PsoActivity extends NativeActivity {
    static { System.loadLibrary("psobb"); }
    static native void nativeText(String s);
    static native void nativeKey(int keycode, boolean down);
    static native void nativeImeHeight(int px);
    static native void nativeSetting(String key, float value);
    static native float nativeGetSetting(String key);

    private SettingsOverlay overlay;
    private ServerLauncher server;

    private TextSink sink;
    private boolean shown;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        overlay = new SettingsOverlay(this);
        overlay.pushSaved();
        server = new ServerLauncher(this);
        server.start();
        sink = new TextSink(this);
        addContentView(sink, new ViewGroup.LayoutParams(1, 1));
        getWindow().getDecorView().setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
            @Override public WindowInsets onApplyWindowInsets(View v, WindowInsets in) {
                int ime = in.getInsets(WindowInsets.Type.ime()).bottom;
                nativeImeHeight(ime);
                if (ime == 0 && shown) { shown = false; sink.editing = false; sink.clearFocus(); sink.setFocusable(false); sink.setFocusableInTouchMode(false); }
                return v.onApplyWindowInsets(in);
            }
        });
    }

    @Override protected void onDestroy() {
        server.stop();
        super.onDestroy();
    }

    @Override public void onWindowFocusChanged(boolean focus) {
        super.onWindowFocusChanged(focus);
        if (focus) overlay.showGear();
    }

    // called from native code (any thread): Select + Start
    public void openSettings() {
        runOnUiThread(new Runnable() { @Override public void run() { overlay.openPanel(); } });
    }

    // called from native code (any thread): the game opened / closed a text field
    public void setKeyboard(final boolean show) {
        runOnUiThread(new Runnable() {
            @Override public void run() {
                InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
                if (!show) hide(imm); else open(imm);
            }
        });
    }
    // The text view takes focus (and calls itself an editor) only while the keyboard should be up;
    // otherwise Android re-shows the keyboard on its own whenever the window regains focus.
    private void open(InputMethodManager imm) {
        sink.editing = true; sink.setFocusable(true); sink.setFocusableInTouchMode(true); sink.requestFocus();
        imm.restartInput(sink); imm.showSoftInput(sink, InputMethodManager.SHOW_FORCED); shown = true;
    }
    private void hide(InputMethodManager imm) {
        imm.hideSoftInputFromWindow(sink.getWindowToken(), 0);
        sink.editing = false; sink.clearFocus(); sink.setFocusable(false); sink.setFocusableInTouchMode(false);
        imm.restartInput(sink); shown = false;
    }

    // called from native code (any thread)
    public void toggleKeyboard() {
        runOnUiThread(new Runnable() {
            @Override public void run() {
                InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
                if (shown) hide(imm); else open(imm);
            }
        });
    }

    static class TextSink extends View {
        boolean editing;
        TextSink(Context c) { super(c); setFocusable(false); }
        @Override public boolean onCheckIsTextEditor() { return editing; }
        @Override public InputConnection onCreateInputConnection(EditorInfo o) {
            o.inputType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS;
            o.imeOptions = EditorInfo.IME_FLAG_NO_FULLSCREEN | EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_ACTION_DONE;
            return new BaseInputConnection(this, false) {
                private String comp = "";
                private void replace(String next) {   // turn the composing text into `next` with backspaces + typing
                    int k = 0;
                    while (k < comp.length() && k < next.length() && comp.charAt(k) == next.charAt(k)) k++;
                    for (int i = comp.length(); i > k; i--) tap(KeyEvent.KEYCODE_DEL);
                    if (k < next.length()) nativeText(next.substring(k));
                    comp = next;
                }
                @Override public boolean setComposingText(CharSequence t, int pos) { replace(t.toString()); return true; }
                @Override public boolean finishComposingText() { comp = ""; return true; }
                @Override public boolean commitText(CharSequence t, int pos) { replace(t.toString()); comp = ""; return true; }
                @Override public boolean deleteSurroundingText(int before, int after) {
                    for (int i = 0; i < before; i++) tap(KeyEvent.KEYCODE_DEL);
                    return true;
                }
                @Override public boolean sendKeyEvent(KeyEvent e) {
                    if (e.getAction() == KeyEvent.ACTION_DOWN || e.getAction() == KeyEvent.ACTION_UP)
                        nativeKey(e.getKeyCode(), e.getAction() == KeyEvent.ACTION_DOWN);
                    return true;
                }
                @Override public boolean performEditorAction(int a) { tap(KeyEvent.KEYCODE_ENTER); return true; }
            };
        }
        static void tap(int k) { nativeKey(k, true); nativeKey(k, false); }
    }
}
