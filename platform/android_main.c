// Android NativeActivity platform layer: window, input, logging, and the game thread.
// Game files live in the app's external files dir: /sdcard/Android/data/<package>/files/game
// (PsoBB.exe = the patched PsoBB_clean.exe, plus data/ etc.). Optional keymap.txt there:
// lines "<android keycode> <DIK hex> <VK hex>" override the gamepad/keyboard defaults below.
#include <android/log.h>
#include <android/window.h>
#include <android_native_app_glue.h>
#include <jni.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int game_main(const char *exe, const char *root);
void gl_set_window(void *w);
void input_pointer(int cx, int cy, int button, int down);
void input_key(int dik, int vk, int ch, int down);
extern int gl_view[4], gl_bb_w, gl_bb_h, gl_target_w, gl_target_h;
void android_text_init(JavaVM *vm);

// ---- logging: stdout/stderr -> logcat and files/log.txt --------------------------------------
static FILE *logfile;
static void *log_thread(void *arg) {
    int fd = (int)(intptr_t)arg;
    char buf[4096], line[4096]; size_t n = 0;
    ssize_t r;
    while ((r = read(fd, buf, sizeof buf)) > 0) {
        if (logfile) { fwrite(buf, 1, (size_t)r, logfile); fflush(logfile); }
        for (ssize_t i = 0; i < r; i++) {
            if (buf[i] == '\n' || n == sizeof line - 1) { line[n] = 0; __android_log_write(ANDROID_LOG_INFO, "psobb", line); n = 0; }
            if (buf[i] != '\n') line[n++] = buf[i];
        }
    }
    return NULL;
}
static void start_logging(const char *dir) {
    char path[512], prev[520]; snprintf(path, sizeof path, "%s/log.txt", dir);
    snprintf(prev, sizeof prev, "%s/log_prev.txt", dir);
    rename(path, prev);
    logfile = fopen(path, "w");
    int p[2]; pipe(p);
    dup2(p[1], 1); dup2(p[1], 2);
    setvbuf(stdout, NULL, _IONBF, 0); setvbuf(stderr, NULL, _IONBF, 0);
    pthread_t t; pthread_create(&t, NULL, log_thread, (void *)(intptr_t)p[0]); pthread_detach(t);
}

// ---- key mapping -------------------------------------------------------------------------------
typedef struct { short dik, vk; } KeyMap;
static KeyMap keymap[512];
static void map(int ak, int dik, int vk) { if (ak >= 0 && ak < 512) keymap[ak] = (KeyMap){(short)dik, (short)vk}; }
static void default_keymap(void) {
    static const char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    static const short dik_letter[26] = {0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32,
                                         0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C};
    for (int i = 0; i < 26; i++) map(AKEYCODE_A + i, dik_letter[i], letters[i]);
    for (int i = 1; i <= 9; i++) map(AKEYCODE_0 + i, 0x01 + i, '0' + i);
    map(AKEYCODE_0, 0x0B, '0');
    for (int i = 0; i < 10; i++) map(AKEYCODE_F1 + i, 0x3B + i, 0x70 + i);
    map(AKEYCODE_F11, 0x57, 0x7A); map(AKEYCODE_F12, 0x58, 0x7B);
    map(AKEYCODE_ENTER, 0x1C, 0x0D); map(AKEYCODE_NUMPAD_ENTER, 0x9C, 0x0D);
    map(AKEYCODE_ESCAPE, 0x01, 0x1B); map(AKEYCODE_BACK, 0x01, 0x1B);
    map(AKEYCODE_SPACE, 0x39, 0x20); map(AKEYCODE_DEL, 0x0E, 0x08); map(AKEYCODE_TAB, 0x0F, 0x09);
    map(AKEYCODE_SHIFT_LEFT, 0x2A, 0x10); map(AKEYCODE_SHIFT_RIGHT, 0x36, 0x10);
    map(AKEYCODE_CTRL_LEFT, 0x1D, 0x11); map(AKEYCODE_CTRL_RIGHT, 0x9D, 0x11);
    map(AKEYCODE_DPAD_UP, 0xC8, 0x26); map(AKEYCODE_DPAD_DOWN, 0xD0, 0x28);
    map(AKEYCODE_DPAD_LEFT, 0xCB, 0x25); map(AKEYCODE_DPAD_RIGHT, 0xCD, 0x27);
    map(AKEYCODE_DPAD_CENTER, 0x1C, 0x0D);
    // gamepad (a guess at PSO BB's keyboard defaults; override in keymap.txt)
    map(AKEYCODE_BUTTON_A, 0x1C, 0x0D);       // Enter: confirm / talk
    map(AKEYCODE_BUTTON_B, 0x01, 0x1B);       // Escape: cancel
    map(AKEYCODE_BUTTON_X, 0x2C, 'Z');        // action palette 1
    map(AKEYCODE_BUTTON_Y, 0x2D, 'X');        // action palette 2
    map(AKEYCODE_BUTTON_R1, 0x2E, 'C');       // action palette 3
    map(AKEYCODE_BUTTON_L1, 0x1D, 0x11);      // Ctrl: palette switch
    map(AKEYCODE_BUTTON_R2, 0x2A, 0x10);      // Shift
    map(AKEYCODE_BUTTON_L2, 0x39, 0x20);      // Space
    map(AKEYCODE_BUTTON_START, 0x1C, 0x0D);
    map(AKEYCODE_BUTTON_SELECT, 0x01, 0x1B);
}
static void load_keymap(const char *dir) {
    char path[512]; snprintf(path, sizeof path, "%s/keymap.txt", dir);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[128]; int n = 0;
    while (fgets(line, sizeof line, f)) {
        int ak; unsigned dik, vk = 0;
        if (line[0] != '#' && sscanf(line, "%d %x %x", &ak, &dik, &vk) >= 2) { map(ak, (int)dik, (int)vk); n++; }
    }
    fclose(f);
    fprintf(stderr, "[input] keymap.txt: %d entries\n", n);
}

// ---- JNI helpers on the activity thread: soft keyboard, key characters ------------------------
static struct android_app *g_app;
static JNIEnv *main_env(void) {   // this thread's JNIEnv (attaching it if needed)
    JavaVM *vm = g_app->activity->vm;
    JNIEnv *e = NULL;
    if ((*vm)->GetEnv(vm, (void **)&e, JNI_VERSION_1_6) != JNI_OK) (*vm)->AttachCurrentThread(vm, &e, NULL);
    return e;
}
// The game is waiting for text (a text field has focus): show or hide the soft keyboard.
static void text_input(int active) {
    JNIEnv *e = main_env();
    jobject act = g_app->activity->clazz;
    jclass cAct = (*e)->GetObjectClass(e, act);
    (*e)->CallVoidMethod(e, act, (*e)->GetMethodID(e, cAct, "setKeyboard", "(Z)V"), (jboolean)(active != 0));
    if ((*e)->ExceptionCheck(e)) { (*e)->ExceptionDescribe(e); (*e)->ExceptionClear(e); }
    (*e)->DeleteLocalRef(e, cAct);
    fprintf(stderr, "[input] text field %s: soft keyboard %s\n", active ? "active" : "closed", active ? "shown" : "hidden");
}
static void toggle_keyboard(void) {   // PsoActivity.toggleKeyboard (focuses its text sink)
    JNIEnv *e = main_env();
    jobject act = g_app->activity->clazz;
    jclass cAct = (*e)->GetObjectClass(e, act);
    (*e)->CallVoidMethod(e, act, (*e)->GetMethodID(e, cAct, "toggleKeyboard", "()V"));
    if ((*e)->ExceptionCheck(e)) { (*e)->ExceptionDescribe(e); (*e)->ExceptionClear(e); }
    (*e)->DeleteLocalRef(e, cAct);
    fprintf(stderr, "[input] soft keyboard toggled\n");
}
static void open_settings(void) {   // PsoActivity.openSettings (the overlay panel)
    JNIEnv *e = main_env();
    jobject act = g_app->activity->clazz;
    jclass cAct = (*e)->GetObjectClass(e, act);
    (*e)->CallVoidMethod(e, act, (*e)->GetMethodID(e, cAct, "openSettings", "()V"));
    if ((*e)->ExceptionCheck(e)) { (*e)->ExceptionDescribe(e); (*e)->ExceptionClear(e); }
    (*e)->DeleteLocalRef(e, cAct);
}
static int key_char(int device, int ak, int meta) {   // KeyCharacterMap.load(device).get(keycode, meta)
    JNIEnv *e = main_env();
    jclass c = (*e)->FindClass(e, "android/view/KeyCharacterMap");
    jobject m = (*e)->CallStaticObjectMethod(e, c, (*e)->GetStaticMethodID(e, c, "load", "(I)Landroid/view/KeyCharacterMap;"), device);
    int ch = 0;
    if (!(*e)->ExceptionCheck(e) && m) ch = (*e)->CallIntMethod(e, m, (*e)->GetMethodID(e, c, "get", "(II)I"), ak, meta);
    if ((*e)->ExceptionCheck(e)) { (*e)->ExceptionClear(e); ch = 0; }
    if (m) (*e)->DeleteLocalRef(e, m);
    (*e)->DeleteLocalRef(e, c);
    return ch & 0x80000000 ? 0 : ch;   // COMBINING_ACCENT flag -> nothing
}

static int input_trace;
static void key_full(int ak, int down, int ch) {
    if (input_trace) fprintf(stderr, "[input] key %d %s%s dik %x\n", ak, down ? "down" : "up", ch ? " (char)" : "", ak >= 0 && ak < 512 ? keymap[ak].dik : 0);
    int dik = ak >= 0 && ak < 512 ? keymap[ak].dik : 0, vk = ak >= 0 && ak < 512 ? keymap[ak].vk : 0;
    if (!dik && !ch) return;
    if (ak >= AKEYCODE_BUTTON_A && ak <= AKEYCODE_BUTTON_MODE) ch = vk == 0x0D ? 0x0D : 0;   // pads don't type
    if (vk == 0x0D || vk == 0x08 || vk == 0x1B) ch = vk;
    input_key(dik, vk, ch, down);
}
// ---- PsoActivity natives: text from the soft keyboard's InputConnection --------------------------
JNIEXPORT void JNICALL Java_com_psobb_port_PsoActivity_nativeText(JNIEnv *e, jclass c, jstring s) {
    const jchar *u = (*e)->GetStringChars(e, s, NULL);
    jsize n = (*e)->GetStringLength(e, s);
    for (jsize i = 0; i < n; i++) {
        int ch = u[i];
        if (input_trace) fprintf(stderr, "[input] ime char\n");   // never the character: it may be a password
        if (ch == '\n') { key_full(AKEYCODE_ENTER, 1, 0); key_full(AKEYCODE_ENTER, 0, 0); }
        else input_key(0, 0, ch, 1);
    }
    (*e)->ReleaseStringChars(e, s, u);
    (void)c;
}
JNIEXPORT void JNICALL Java_com_psobb_port_PsoActivity_nativeKey(JNIEnv *e, jclass c, jint k, jboolean down) {
    key_full(k, down, 0); (void)e; (void)c;
}
// ---- settings overlay (PsoActivity): live values, by name ------------------------------------------
extern float cam_sens_x, cam_sens_y;
extern int cam_invert_x, cam_invert_y, cam_follow;
extern volatile int gl_interp_want, gl_aniso, gl_hud_wide, net_local_wait;
extern int gl_interp_get(void);
extern void camera_settings_init(void);
JNIEXPORT void JNICALL Java_com_psobb_port_PsoActivity_nativeSetting(JNIEnv *e, jclass c, jstring key, jfloat v) {
    const char *k = (*e)->GetStringUTFChars(e, key, NULL);
    camera_settings_init();
    if (!strcmp(k, "turn_speed")) cam_sens_x = v;
    else if (!strcmp(k, "tilt_speed")) cam_sens_y = v;
    else if (!strcmp(k, "invert_x")) cam_invert_x = v != 0;
    else if (!strcmp(k, "invert_y")) cam_invert_y = v != 0;
    else if (!strcmp(k, "auto_camera")) cam_follow = v != 0;
    else if (!strcmp(k, "fps")) gl_interp_want = v >= 120 ? 4 : v >= 60 ? 2 : 1;
    else if (!strcmp(k, "aniso")) gl_aniso = (int)v;
    else if (!strcmp(k, "hud_wide")) gl_hud_wide = v != 0;
    else if (!strcmp(k, "server_local")) net_local_wait = v != 0;
    fprintf(stderr, "[settings] %s = %g\n", k, v);
    (*e)->ReleaseStringUTFChars(e, key, k);
    (void)c;
}
JNIEXPORT jfloat JNICALL Java_com_psobb_port_PsoActivity_nativeGetSetting(JNIEnv *e, jclass c, jstring key) {
    const char *k = (*e)->GetStringUTFChars(e, key, NULL);
    camera_settings_init();
    float v = 0;
    if (!strcmp(k, "turn_speed")) v = cam_sens_x;
    else if (!strcmp(k, "tilt_speed")) v = cam_sens_y;
    else if (!strcmp(k, "invert_x")) v = (float)cam_invert_x;
    else if (!strcmp(k, "invert_y")) v = (float)cam_invert_y;
    else if (!strcmp(k, "auto_camera")) v = cam_follow > 0;
    else if (!strcmp(k, "fps")) v = (float)(gl_interp_get() * 30);
    else if (!strcmp(k, "aniso")) v = (float)gl_aniso;
    else if (!strcmp(k, "hud_wide")) v = (float)gl_hud_wide;
    (*e)->ReleaseStringUTFChars(e, key, k);
    (void)c;
    return v;
}
extern int gl_ime_h;
JNIEXPORT void JNICALL Java_com_psobb_port_PsoActivity_nativeImeHeight(JNIEnv *e, jclass c, jint px) {
    gl_ime_h = px; (void)e; (void)c;
    if (input_trace) fprintf(stderr, "[input] keyboard height %d\n", px);
}

static void key(int ak, int down, int shift) { key_full(ak, down, 0); (void)shift; }

// analog stick / hat -> arrow keys
static int axis_state[4];   // left, right, up, down held
static void axis_keys(float x, float y) {
    int want[4] = {x < -0.5f, x > 0.5f, y < -0.5f, y > 0.5f};
    static const int ak[4] = {AKEYCODE_DPAD_LEFT, AKEYCODE_DPAD_RIGHT, AKEYCODE_DPAD_UP, AKEYCODE_DPAD_DOWN};
    for (int i = 0; i < 4; i++) if (want[i] != axis_state[i]) { axis_state[i] = want[i]; key(ak[i], want[i], 0); }
}
static int trig_state[2];
static void trigger(int i, float v, int ak) { int d = v > 0.5f; if (d != trig_state[i]) { trig_state[i] = d; key(ak, d, 0); } }

static void pointer(float x, float y, int button, int down) {
    if (gl_view[2] <= 0 || gl_view[3] <= 0) return;
    int cx = (int)((x - (float)gl_view[0]) * (float)gl_bb_w / (float)gl_view[2]);
    int cy = (int)((y - (float)gl_view[1]) * (float)gl_bb_h / (float)gl_view[3]);
    if (cx < 0) cx = 0; if (cy < 0) cy = 0;
    if (cx >= gl_bb_w) cx = gl_bb_w - 1; if (cy >= gl_bb_h) cy = gl_bb_h - 1;
    input_pointer(cx, cy, button, down);
}

// ---- gamepad -> DirectInput gamepad (once the game has acquired it; keys before that) -------------
extern float di_pad_axis[6];
extern uint32_t di_pad_buttons, di_pad_latch;
extern int di_pad_pov_latch, di_pad_pov, di_pad_present, di_pad_acquired;
static int pad_hat_x, pad_hat_y, pad_dpad[4];   // dpad as keys: up down left right
static void pad_pov(void) {
    int x = pad_hat_x + (pad_dpad[3] - pad_dpad[2]), y = pad_hat_y + (pad_dpad[1] - pad_dpad[0]);
    if (x > 1) x = 1;
    if (x < -1) x = -1;
    if (y > 1) y = 1;
    if (y < -1) y = -1;
    static const int ang[3][3] = {{31500, 0, 4500}, {27000, -1, 9000}, {22500, 18000, 13500}};   // [y+1][x+1]
    di_pad_pov = ang[y + 1][x + 1];
}
// DirectInput button numbers, ordered for the game's default pad layout (from the server's system
// file): confirm is index 0 and cancel index 2, so B is 2 and X is 1; the game's L (camera
// recentre) is index 5 and R index 4, and its Start is index 6 and Select 7.
static int pad_button_of(int ak) {
    switch (ak) {
    case AKEYCODE_BUTTON_A: return 0; case AKEYCODE_BUTTON_B: return 2; case AKEYCODE_BUTTON_X: return 1;
    case AKEYCODE_BUTTON_Y: return 3; case AKEYCODE_BUTTON_L1: return 5; case AKEYCODE_BUTTON_R1: return 4;
    case AKEYCODE_BUTTON_SELECT: case AKEYCODE_BACK: return 7; case AKEYCODE_BUTTON_START: return 6;
    case AKEYCODE_BUTTON_THUMBR: return 9; case AKEYCODE_BUTTON_L2: return 10; case AKEYCODE_BUTTON_R2: return 11;
    default: return -1;
    }
}
static int pad_key(int ak, int down) {   // a gamepad key event: 1 if it went to the DirectInput pad
    int b = pad_button_of(ak), d = ak == AKEYCODE_DPAD_UP ? 0 : ak == AKEYCODE_DPAD_DOWN ? 1 : ak == AKEYCODE_DPAD_LEFT ? 2 : ak == AKEYCODE_DPAD_RIGHT ? 3 : -1;
    // Select held + Start: the settings overlay (neither press reaches the game)
    if (down && ((b == 7 && (di_pad_buttons & (1u << 6))) || (b == 6 && (di_pad_buttons & (1u << 7))))) {
        di_pad_buttons &= ~((1u << 6) | (1u << 7)); di_pad_latch &= ~((1u << 6) | (1u << 7));
        open_settings();
        return 1;
    }
    if (b >= 0) { if (down) { di_pad_buttons |= 1u << b; di_pad_latch |= 1u << b; } else di_pad_buttons &= ~(1u << b); }
    if (d >= 0) { pad_dpad[d] = down; pad_pov(); if (down) di_pad_pov_latch = di_pad_pov; }
    if (input_trace && (b >= 0 || d >= 0)) fprintf(stderr, "[input] pad %s %s\n", b >= 0 ? "button" : "dpad", down ? "down" : "up");
    return (b >= 0 || d >= 0) && di_pad_acquired;
}

static int32_t on_input(struct android_app *app, AInputEvent *e) {
    int type = AInputEvent_getType(e), src = AInputEvent_getSource(e);
    if (type == AINPUT_EVENT_TYPE_KEY) {
        int a = AKeyEvent_getAction(e);
        if (a == AKEY_EVENT_ACTION_MULTIPLE) return 1;
        if (AKeyEvent_getRepeatCount(e) > 0 && a == AKEY_EVENT_ACTION_DOWN) return 1;
        int ak = AKeyEvent_getKeyCode(e);
        if (ak == AKEYCODE_VOLUME_UP || ak == AKEYCODE_VOLUME_DOWN) return 0;
        if (ak == AKEYCODE_BUTTON_THUMBL) { if (a == AKEY_EVENT_ACTION_DOWN) toggle_keyboard(); return 1; }
        int down = a == AKEY_EVENT_ACTION_DOWN, ch = 0;
        int is_pad = (src & AINPUT_SOURCE_GAMEPAD) == AINPUT_SOURCE_GAMEPAD || (src & AINPUT_SOURCE_DPAD) == AINPUT_SOURCE_DPAD;
        if (is_pad && pad_key(ak, down)) return 1;
        if (down && !is_pad) ch = key_char(AInputEvent_getDeviceId(e), ak, AKeyEvent_getMetaState(e));
        key_full(ak, down, ch);
        return 1;
    }
    if (type != AINPUT_EVENT_TYPE_MOTION) return 0;
    if ((src & AINPUT_SOURCE_JOYSTICK) == AINPUT_SOURCE_JOYSTICK) {
        float x = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_X, 0), y = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_Y, 0);
        float hx = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_HAT_X, 0), hy = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_HAT_Y, 0);
        float lt = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_LTRIGGER, 0) + AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_BRAKE, 0);
        float rt = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_RTRIGGER, 0) + AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_GAS, 0);
        di_pad_axis[0] = x; di_pad_axis[1] = y; di_pad_axis[2] = lt - rt;
        di_pad_axis[3] = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_Z, 0); di_pad_axis[4] = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_RZ, 0);
        pad_hat_x = hx > 0.5f ? 1 : hx < -0.5f ? -1 : 0; pad_hat_y = hy > 0.5f ? 1 : hy < -0.5f ? -1 : 0; pad_pov();
        if (lt > 0.5f) di_pad_buttons |= 1u << 10; else di_pad_buttons &= ~(1u << 10);
        if (rt > 0.5f) di_pad_buttons |= 1u << 11; else di_pad_buttons &= ~(1u << 11);
        if (di_pad_acquired) return 1;
        axis_keys(x + hx, y + hy);
        trigger(0, lt, AKEYCODE_BUTTON_L2); trigger(1, rt, AKEYCODE_BUTTON_R2);
        return 1;
    }
    int a = AMotionEvent_getAction(e) & AMOTION_EVENT_ACTION_MASK;
    if (a == AMOTION_EVENT_ACTION_POINTER_DOWN && AMotionEvent_getPointerCount(e) == 2) {   // two-finger tap
        pointer(AMotionEvent_getX(e, 0), AMotionEvent_getY(e, 0), 1, 0);
        toggle_keyboard();
        return 1;
    }
    if (AMotionEvent_getPointerCount(e) > 1) return 1;
    float x = AMotionEvent_getX(e, 0), y = AMotionEvent_getY(e, 0);
    if (a == AMOTION_EVENT_ACTION_DOWN) { pointer(x, y, 0, 0); pointer(x, y, 1, 1); }
    else if (a == AMOTION_EVENT_ACTION_MOVE || a == AMOTION_EVENT_ACTION_HOVER_MOVE) pointer(x, y, 0, 0);
    else if (a == AMOTION_EVENT_ACTION_UP || a == AMOTION_EVENT_ACTION_CANCEL) pointer(x, y, 1, 0);
    return 1;
}

// ---- game thread -------------------------------------------------------------------------------
static char game_dir[512], exe_path[600];
static void *game_thread(void *arg) {
    int r = game_main(exe_path, game_dir);
    fprintf(stderr, "[android] game exited with %d\n", r);
    fflush(NULL);
    _exit(r);
}
extern volatile int dsound_muted;
static int started;

static void on_cmd(struct android_app *app, int32_t cmd) {
    switch (cmd) {
    case APP_CMD_INIT_WINDOW:
        if (!app->window) break;
        if (!gl_target_w) {
            gl_target_w = ANativeWindow_getWidth(app->window); gl_target_h = ANativeWindow_getHeight(app->window);
            if (gl_target_h > gl_target_w) { int t = gl_target_w; gl_target_w = gl_target_h; gl_target_h = t; }
            fprintf(stderr, "[android] window %dx%d\n", gl_target_w, gl_target_h);
        }
        gl_set_window(app->window);
        if (!started) {
            started = 1;
            if (access(exe_path, R_OK)) {
                fprintf(stderr, "[android] %s not found: push the game folder there (see README)\n", exe_path);
                ANativeActivity_finish(app->activity);
                break;
            }
            pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 64 << 20);
            pthread_t t; pthread_create(&t, &at, game_thread, NULL);
            pthread_attr_destroy(&at);
        }
        break;
    case APP_CMD_TERM_WINDOW:
        gl_set_window(NULL);
        break;
    case APP_CMD_STOP:    // in the background: silence (the game keeps running, so online play stays connected)
        dsound_muted = 1;
        fprintf(stderr, "[android] in the background: sound off\n");
        break;
    case APP_CMD_START:
        if (dsound_muted) fprintf(stderr, "[android] back in front: sound on\n");
        dsound_muted = 0;
        break;
    }
}

void android_main(struct android_app *app) {
    g_app = app;
    const char *base = app->activity->externalDataPath;
    if (!base) base = app->activity->internalDataPath;
    snprintf(game_dir, sizeof game_dir, "%s/game", base);
    snprintf(exe_path, sizeof exe_path, "%s/PsoBB.exe", game_dir);
    start_logging(base);
    fprintf(stderr, "[android] files dir %s\n", base);
    android_text_init(app->activity->vm);
    char envp[600]; snprintf(envp, sizeof envp, "%s/env.txt", game_dir);   // KEY=VALUE lines -> setenv
    FILE *ef = fopen(envp, "r");
    if (ef) {
        char line[512];
        while (fgets(line, sizeof line, ef)) {
            line[strcspn(line, "\r\n")] = 0;
            char *eq = strchr(line, '=');
            if (line[0] != '#' && eq) { *eq = 0; setenv(line, eq + 1, 1); fprintf(stderr, "[android] env %s=%s\n", line, eq + 1); }
        }
        fclose(ef);
    }
    input_trace = getenv("INPUT_TRACE") != NULL;
    { const char *pp = getenv("PSO_PAD"); di_pad_present = !pp || atoi(pp) != 0; }   // PSO_PAD=0: gamepad drives the keyboard instead
    { extern void (*text_input_hook)(int); const char *k = getenv("PSO_AUTO_KEYBOARD"); if (!k || atoi(k)) text_input_hook = text_input; }
    default_keymap();
    load_keymap(game_dir);
    ANativeActivity_setWindowFlags(app->activity, AWINDOW_FLAG_KEEP_SCREEN_ON | AWINDOW_FLAG_FULLSCREEN, 0);
    app->onAppCmd = on_cmd;
    app->onInputEvent = on_input;
    for (;;) {
        int events; struct android_poll_source *src;
        while (ALooper_pollOnce(-1, NULL, &events, (void **)&src) >= 0) {
            if (src) src->process(app, src);
            if (app->destroyRequested) { fprintf(stderr, "[android] destroy requested\n"); fflush(NULL); _exit(0); }
        }
    }
}
