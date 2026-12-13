// DirectInput 8: keyboard, mouse and one gamepad, fed from host-side state (set by the platform
// layer). The gamepad looks like a standard HID pad: X/Y left stick, Rx/Ry right stick, Z triggers,
// one POV hat (d-pad), 12 buttons (A B X Y L1 R1 Select Start L3 R3 L2 R2).
#include <time.h>
#include "com.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "imports.h"
#include "win32_kernel.h"

uint8_t di_keys[256];                         // DIK_* scan codes, 0x80 = down
uint8_t di_keys_latch[256];                   // pressed since the last poll (a tap shorter than a frame)
uint64_t di_keys_until[256];                  // a tap stays down until this time (ms), so menus see it
int32_t di_mouse_dx, di_mouse_dy, di_mouse_dz;
uint8_t di_mouse_buttons[8];

#define DI_OK 0u
#define DIERR_NOTFOUND 0x80070002u
#define RET(v) do { W32(EAX, (v)); return; } while (0)
enum { DEV_KEYBOARD = 1, DEV_MOUSE = 2, DEV_PAD = 3 };
// gamepad state from the platform layer: axes -1..1 (lx, ly, z, rx, ry, rz), buttons, POV in
// hundredths of a degree (-1 = centred)
float di_pad_axis[6];
uint32_t di_pad_buttons, di_pad_latch;   // latch: pressed since the last poll (taps shorter than a frame)
int di_pad_pov_latch = -1;
int di_pad_pov = -1, di_pad_present, di_pad_acquired;
enum { PAD_AXES = 6, PAD_BUTTONS = 12 };
#define PAD_GUID1 0x50534F42u   // 'PSOB': instance / product GUID Data1 of the gamepad
typedef struct { uint32_t ofs; int kind, index; } PadObj;   // kind 1 axis, 2 button, 3 pov
typedef struct {
    int kind, refs, acquired;
    uint32_t data_size; int nobj; PadObj obj[64];
    int32_t rmin[PAD_AXES], rmax[PAD_AXES]; uint32_t dead[PAD_AXES];
} DiDevice;

static void qi(Cpu *c) { if (ARG(2)) ST32(ARG(2), 0); RET(E_NOINTERFACE); }
static void ok(Cpu *c) { RET(DI_OK); }
static void addref(Cpu *c) { RET(2); }
static void release(Cpu *c) { RET(1); }

static void dev_GetCapabilities(Cpu *c) {
    DiDevice *d = com_host(ARG(0)); uint32_t p = ARG(1);
    uint32_t sz = LD32(p);
    memset(G + p + 4, 0, sz > 4 ? sz - 4 : 0);
    ST32(p + 4, 1);                                       // DIDC_ATTACHED
    ST32(p + 8, d->kind == DEV_KEYBOARD ? 0x13 : d->kind == DEV_MOUSE ? 0x12 : 0x10215);   // KEYBOARD / MOUSE / HID GAMEPAD
    ST32(p + 12, d->kind == DEV_MOUSE ? 3 : d->kind == DEV_PAD ? PAD_AXES : 0);            // axes
    ST32(p + 16, d->kind == DEV_MOUSE ? 3 : d->kind == DEV_PAD ? PAD_BUTTONS : 128);       // buttons
    if (sz >= 24) ST32(p + 20, d->kind == DEV_PAD ? 1 : 0);                                // POVs
    RET(DI_OK);
}
static void dev_Acquire(Cpu *c) {
    DiDevice *d = com_host(ARG(0)); d->acquired = 1;
    if (d->kind == DEV_PAD && !di_pad_acquired) { di_pad_acquired = 1; fprintf(stderr, "[dinput] gamepad acquired\n"); }
    RET(DI_OK);
}
static void dev_Unacquire(Cpu *c) { DiDevice *d = com_host(ARG(0)); d->acquired = 0; RET(DI_OK); }

// ---- gamepad ------------------------------------------------------------------------------------
// axis GUID Data1 values (A36D02xx-...): X E0, Y E1, Z E2, Rz E3, Slider E4, Rx F4, Ry F5;
// Button A36D02F0, POV A36D02F2.
static int axis_of_guid(uint32_t g) {
    switch (g) {
    case 0xA36D02E0u: return 0; case 0xA36D02E1u: return 1; case 0xA36D02E2u: return 2;
    case 0xA36D02F4u: return 3; case 0xA36D02F5u: return 4; case 0xA36D02E3u: return 5;
    default: return -1;
    }
}
static void pad_SetDataFormat(DiDevice *d, uint32_t f) {   // DIDATAFORMAT {dwSize, dwObjSize, dwFlags, dwDataSize, dwNumObjs, rgodf}
    d->data_size = LD32(f + 12);
    uint32_t n = LD32(f + 16), objs = LD32(f + 20), osz = LD32(f + 4) ? LD32(f + 4) : 16;
    int next_axis = 0, next_button = 0, next_pov = 0;
    d->nobj = 0;
    for (uint32_t i = 0; i < n && d->nobj < 64; i++) {
        uint32_t o = objs + i * osz, pg = LD32(o), ofs = LD32(o + 4), type = LD32(o + 8);
        uint32_t g = pg ? LD32(pg) : 0, inst = (type >> 8) & 0xFFFF, aspect = LD32(o + 12) & 0xF00;
        if (aspect && aspect != 0x100) continue;   // velocity / acceleration / force axes stay 0
        int any = inst == 0xFFFF;
        PadObj *po = &d->obj[d->nobj];
        po->ofs = ofs; po->kind = 0;
        if ((type & 3) || axis_of_guid(g) >= 0) {   // DIDFT_AXIS
            int a = axis_of_guid(g);
            if (a < 0) a = any ? next_axis : (int)inst;
            if (a < PAD_AXES) { po->kind = 1; po->index = a; next_axis = a + 1; }
        } else if ((type & 0x0C) || g == 0xA36D02F0u) {   // DIDFT_BUTTON
            int b = any ? next_button : (int)inst;
            if (b < PAD_BUTTONS) { po->kind = 2; po->index = b; next_button = b + 1; }
        } else if ((type & 0x10) || g == 0xA36D02F2u) {   // DIDFT_POV
            int v = any ? next_pov : (int)inst;
            if (v < 1) { po->kind = 3; po->index = v; next_pov = v + 1; }
        }
        if (po->kind) d->nobj++;
    }
    fprintf(stderr, "[dinput] gamepad data format: %u bytes, %u objects (%d mapped)\n", d->data_size, n, d->nobj);
}
static int32_t pad_axis_value(DiDevice *d, int a) {
    float v = di_pad_axis[a];
    if (fabsf(v) * 10000.0f < (float)d->dead[a]) v = 0;
    if (v < -1) v = -1;
    if (v > 1) v = 1;
    return d->rmin[a] + (int32_t)lroundf((v + 1) * 0.5f * (float)(d->rmax[a] - d->rmin[a]));
}
static void pad_state(DiDevice *d, uint32_t p, uint32_t n) {
    memset(G + p, 0, n);
    for (int i = 0; i < d->nobj; i++) {
        PadObj *o = &d->obj[i];
        if (o->kind == 1 && o->ofs + 4 <= n) ST32(p + o->ofs, (uint32_t)pad_axis_value(d, o->index));
        else if (o->kind == 2 && o->ofs < n) ST8(p + o->ofs, ((di_pad_buttons | di_pad_latch) >> o->index) & 1 ? 0x80 : 0);
        else if (o->kind == 3 && o->ofs + 4 <= n) ST32(p + o->ofs, (uint32_t)(di_pad_pov >= 0 ? di_pad_pov : di_pad_pov_latch));
    }
    di_pad_latch = 0; di_pad_pov_latch = -1;
}
static void pad_SetProperty(DiDevice *d, uint32_t guid, uint32_t hdr) {   // DIPROPHEADER {dwSize, dwHeaderSize, dwObj, dwHow}
    uint32_t obj = LD32(hdr + 8), how = LD32(hdr + 12);
    int which = -1;   // -1: every axis
    if (how == 1) for (int i = 0; i < d->nobj; i++) if (d->obj[i].ofs == obj && d->obj[i].kind == 1) which = d->obj[i].index;   // DIPH_BYOFFSET
    for (int a = 0; a < PAD_AXES; a++) {
        if (which >= 0 && a != which) continue;
        if (guid == 4) { d->rmin[a] = (int32_t)LD32(hdr + 16); d->rmax[a] = (int32_t)LD32(hdr + 20); }   // DIPROP_RANGE
        else if (guid == 5) d->dead[a] = LD32(hdr + 16);                                              // DIPROP_DEADZONE
    }
}
static uint32_t pad_instance_buf;
static uint32_t pad_instance(void) {   // DIDEVICEINSTANCEA (580 bytes)
    if (!pad_instance_buf) pad_instance_buf = guest_alloc(0x244);
    uint32_t p = pad_instance_buf;
    memset(G + p, 0, 0x244);
    ST32(p, 0x244);
    ST32(p + 4, PAD_GUID1); ST32(p + 20, PAD_GUID1 + 1);   // guidInstance, guidProduct
    ST32(p + 36, 0x10215);                                  // DI8DEVTYPE_GAMEPAD | standard | HID
    strcpy((char *)G + p + 40, "Gamepad"); strcpy((char *)G + p + 300, "Gamepad");
    ST16(p + 576, 1); ST16(p + 578, 5);                      // HID usage page 1 (generic desktop), usage 5 (game pad)
    return p;
}
static void pad_EnumObjects(Cpu *c, DiDevice *d, uint32_t cb, uint32_t ref) {   // DIDEVICEOBJECTINSTANCEA (316 bytes)
    static const uint32_t axis_guid[PAD_AXES] = {0xA36D02E0u, 0xA36D02E1u, 0xA36D02E2u, 0xA36D02F4u, 0xA36D02F5u, 0xA36D02E3u};
    static const char *axis_name[PAD_AXES] = {"X Axis", "Y Axis", "Z Axis", "X Rotation", "Y Rotation", "Z Rotation"};
    uint32_t p = guest_alloc(0x13C);
    for (int i = 0; i < PAD_AXES + PAD_BUTTONS + 1; i++) {
        memset(G + p, 0, 0x13C);
        ST32(p, 0x13C);
        uint32_t g, ofs, type; char name[32];
        if (i < PAD_AXES) { g = axis_guid[i]; ofs = 4u * (uint32_t)i; type = 0x02u | (uint32_t)i << 8; snprintf(name, sizeof name, "%s", axis_name[i]); }
        else if (i < PAD_AXES + PAD_BUTTONS) { int b = i - PAD_AXES; g = 0xA36D02F0u; ofs = 48u + (uint32_t)b; type = 0x04u | (uint32_t)b << 8; snprintf(name, sizeof name, "Button %d", b); }
        else { g = 0xA36D02F2u; ofs = 32; type = 0x10u; snprintf(name, sizeof name, "Hat Switch"); }
        static const uint8_t tail[8] = {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00};   // GUID_XAxis etc.: A36D02xx-C9F3-11CF-BFC7-444553540000
        ST32(p + 4, g); ST16(p + 8, 0xC9F3); ST16(p + 10, 0x11CF); memcpy(G + p + 12, tail, 8);
        ST32(p + 20, ofs); ST32(p + 24, type);
        strcpy((char *)G + p + 32, name);
        uint32_t args[2] = {p, ref};
        if (!call_guest_fn(c, cb, R32(ESP) - 64, 2, args)) break;   // DIENUM_STOP
    }
    guest_free(p);
}
static void dev_GetDeviceState(Cpu *c) {
    DiDevice *d = com_host(ARG(0)); uint32_t n = ARG(1), p = ARG(2);
    { static unsigned k; if (getenv("DI_TRACE") && (k++ % 300) == 0) fprintf(stderr, "[dinput] GetDeviceState %s %u bytes (call %u)\n", d->kind == DEV_KEYBOARD ? "keyboard" : "mouse", n, k); }
    memset(G + p, 0, n);
    if (d->kind == DEV_PAD) {
        if (!di_pad_acquired) { di_pad_acquired = 1; fprintf(stderr, "[dinput] gamepad in use (polled from %08x, buffer %08x, %u bytes)\n", LD32(R32(ESP)), p, n); }
        { static unsigned k; if (getenv("DI_TRACE") && (k++ % 300) == 0) fprintf(stderr, "[dinput] pad axis map %u %u %u %u\n", LD32(0xadcd90), LD32(0xadcd94), LD32(0xadcd98), LD32(0xadcd9c)); }
        pad_state(d, p, n); RET(DI_OK);
    }
    if (d->kind == DEV_KEYBOARD) {
        struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t now = (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
        for (uint32_t i = 0; i < n && i < 256; i++) {
            G[p + i] = di_keys[i] | di_keys_latch[i] | (di_keys_until[i] > now ? 0x80 : 0);
            di_keys_latch[i] = 0;
        }
    }
    else {
        ST32(p, (uint32_t)di_mouse_dx); ST32(p + 4, (uint32_t)di_mouse_dy); ST32(p + 8, (uint32_t)di_mouse_dz);
        memcpy(G + p + 12, di_mouse_buttons, n > 12 ? (n - 12 < 8 ? n - 12 : 8) : 0);
        di_mouse_dx = di_mouse_dy = di_mouse_dz = 0;
    }
    RET(DI_OK);
}
static void dev_GetDeviceData(Cpu *c) {
    static int n; DiDevice *d = com_host(ARG(0));
    if (n < 5 && getenv("DI_TRACE")) { n++; fprintf(stderr, "[dinput] GetDeviceData %s cb %u count %u flags %x\n", d->kind == DEV_KEYBOARD ? "keyboard" : "mouse", ARG(1), ARG(3) ? LD32(ARG(3)) : 0, ARG(4)); }
    if (ARG(3)) ST32(ARG(3), 0); RET(DI_OK);
}
static void dev_GetProperty(Cpu *c) {
    DiDevice *d = com_host(ARG(0)); uint32_t g = ARG(1), h = ARG(2);
    if (d->kind == DEV_PAD && g == 4) { ST32(h + 16, (uint32_t)d->rmin[0]); ST32(h + 20, (uint32_t)d->rmax[0]); RET(DI_OK); }
    RET(DIERR_NOTFOUND);
}
static void dev_SetProperty(Cpu *c) { DiDevice *d = com_host(ARG(0)); if (d->kind == DEV_PAD && ARG(1) < 0x10000) pad_SetProperty(d, ARG(1), ARG(2)); RET(DI_OK); }
static void dev_SetDataFormat(Cpu *c) { DiDevice *d = com_host(ARG(0)); if (d->kind == DEV_PAD) pad_SetDataFormat(d, ARG(1)); RET(DI_OK); }
static void dev_EnumObjects(Cpu *c) { DiDevice *d = com_host(ARG(0)); if (d->kind == DEV_PAD) pad_EnumObjects(c, d, ARG(1), ARG(2)); RET(DI_OK); }
static void dev_GetDeviceInfo(Cpu *c) {
    DiDevice *d = com_host(ARG(0));
    if (d->kind == DEV_PAD) { uint32_t sz = LD32(ARG(1)); memcpy(G + ARG(1) + 4, G + pad_instance() + 4, sz > 4 && sz <= 0x244 ? sz - 4 : 0); }
    RET(DI_OK);
}

#define M(n, a, f) {#n, a, f}
static const ComMethod device_m[] = {
    M(QueryInterface, 3, qi), M(AddRef, 1, addref), M(Release, 1, release), M(GetCapabilities, 2, dev_GetCapabilities),
    M(EnumObjects, 4, dev_EnumObjects), M(GetProperty, 3, dev_GetProperty), M(SetProperty, 3, dev_SetProperty), M(Acquire, 1, dev_Acquire),
    M(Unacquire, 1, dev_Unacquire), M(GetDeviceState, 3, dev_GetDeviceState), M(GetDeviceData, 5, dev_GetDeviceData),
    M(SetDataFormat, 2, dev_SetDataFormat), M(SetEventNotification, 2, ok), M(SetCooperativeLevel, 3, ok), M(GetObjectInfo, 4, NULL),
    M(GetDeviceInfo, 2, dev_GetDeviceInfo), M(RunControlPanel, 3, ok), M(Initialize, 4, ok), M(CreateEffect, 5, NULL),
    M(EnumEffects, 4, ok), M(GetEffectInfo, 3, NULL), M(GetForceFeedbackState, 2, NULL), M(SendForceFeedbackCommand, 2, ok),
    M(EnumCreatedEffectObjects, 4, ok), M(Escape, 2, NULL), M(Poll, 1, ok), M(SendDeviceData, 5, ok),
    M(EnumEffectsInFile, 5, ok), M(WriteEffectToFile, 5, NULL), M(BuildActionMap, 4, NULL), M(SetActionMap, 4, NULL),
    M(GetImageInfo, 2, NULL)};
_Static_assert(sizeof device_m / sizeof *device_m == 32, "IDirectInputDevice8A has 32 methods");
static ComClass cls_device = {"DINPUT8!IDirectInputDevice8A", 32, device_m, 0};

static void di_CreateDevice(Cpu *c) {   // (rguid, lplpDevice, pUnkOuter)
    uint32_t g = LD32(ARG(1));
    int kind = g == 0x6F1D2B61u ? DEV_KEYBOARD : g == 0x6F1D2B60u ? DEV_MOUSE : g == PAD_GUID1 || g == PAD_GUID1 + 1 ? DEV_PAD : 0;
    if (!kind) { fprintf(stderr, "[dinput] CreateDevice for unknown GUID %08x\n", g); ST32(ARG(2), 0); RET(DIERR_NOTFOUND); }
    DiDevice *d = calloc(1, sizeof *d);
    d->kind = kind; d->refs = 1;
    for (int a = 0; a < PAD_AXES; a++) d->rmax[a] = 65535;
    fprintf(stderr, "[dinput] CreateDevice %s\n", kind == DEV_KEYBOARD ? "keyboard" : kind == DEV_MOUSE ? "mouse" : "gamepad");
    ST32(ARG(2), com_new(&cls_device, d));
    RET(DI_OK);
}
static void di_EnumDevices(Cpu *c) {   // (dwDevType, callback, pvRef, dwFlags)
    uint32_t type = ARG(1) & 0xFF;
    fprintf(stderr, "[dinput] EnumDevices type %u flags %x: %s\n", ARG(1), ARG(4), di_pad_present ? "gamepad" : "no gamepad");
    if (di_pad_present && (type == 0 || type == 4 || type == 0x14 || type == 0x15)) {   // ALL / GAMECTRL / JOYSTICK / GAMEPAD
        uint32_t args[2] = {pad_instance(), ARG(3)};
        call_guest_fn(c, ARG(2), R32(ESP) - 64, 2, args);
    }
    RET(DI_OK);
}

static const ComMethod di_m[] = {
    M(QueryInterface, 3, qi), M(AddRef, 1, addref), M(Release, 1, release), M(CreateDevice, 4, di_CreateDevice),
    M(EnumDevices, 5, di_EnumDevices), M(GetDeviceStatus, 2, ok), M(RunControlPanel, 3, ok), M(Initialize, 3, ok),
    M(FindDevice, 4, NULL), M(EnumDevicesBySemantics, 6, ok), M(ConfigureDevices, 5, NULL)};
_Static_assert(sizeof di_m / sizeof *di_m == 11, "IDirectInput8A has 11 methods");
static ComClass cls_di = {"DINPUT8!IDirectInput8A", 11, di_m, 0};

static void imp_DirectInput8Create(Cpu *c) {   // (hinst, version, riid, ppvOut, punkOuter)
    static uint32_t obj;
    if (!obj) obj = com_new(&cls_di, NULL);
    fprintf(stderr, "[dinput] DirectInput8Create version %x\n", ARG(1));
    ST32(ARG(3), obj);
    RET(DI_OK);
}

const ImportDef dinput_imports[] = {
    {"DINPUT8.DLL!DirectInput8Create", 5, imp_DirectInput8Create},
    {0, 0, 0},
};

// ---- analog camera --------------------------------------------------------------------------------
// The base game only recentres the camera. Like Ephinea's "Analog Camera Control", the right stick
// turns it. The active camera object is *0xa48a54 (class vtable 0xafc590): +0x210 is the yaw it eases
// toward and +0x194 its current yaw (integer angle, 0x10000 = full turn); both are turned each frame.
// PSO_CAM_INVERT=1 reverses the direction; CAM_SPIN=<-1..1> fakes the stick for testing.
// Camera auto-follow. The camera's controller (FUN_004d7a1c, ECX = camera + 0x1e0) turns the target
// yaw (+0x30) toward the angle behind the player (+0x10c, updated every tick) while walking (state
// +0xf8 = 1, unless a recentre is requested: flags +0xfc bit 0), and after ~8 s standing still
// (state 2). With the right stick turning the camera that fights the player, so it is off by
// default: the desired angle is set to the current one, and the idle state is skipped. The recentre
// button is untouched. PSO_CAM_FOLLOW=1 turns auto-follow back on.
int cam_follow = -1;
void camera_follow_probe(Cpu *c) {
    if (cam_follow < 0) { const char *e = getenv("PSO_CAM_FOLLOW"); cam_follow = e && atoi(e); }
    if (cam_follow > 0) return;
    uint32_t o = R32(ECX), state = LD32(o + 0xf8);
    if (state == 2) { ST32(o + 0xf8, 0); ST32(o + 0xf4, 0); }
    else if (state == 1 && !(LD32(o + 0xfc) & 1)) ST32(o + 0x10c, LD32(o + 0x30));
}
// Up/down tilt. The game sets the camera's vertical angle itself (it follows the terrain), so a
// tilt added on top of it kept moving whenever the game re-adjusted. Instead the first push of the
// stick takes over the vertical angle where it is (cam_hold, the sine of the view's forward y in
// radians, i.e. its pitch) and the camera stays at the angle chosen; d3d8_gl.c tilts the drawn view
// by whatever separates the game's angle from it. The recentre button (L1) and a new camera (area
// change) hand the angle back to the game.
int cam_manual;
float cam_hold, cam_hold_prev;   // chosen pitch now and at the previous tick (the drawn frames blend them)
// Settings (the overlay changes them live; the environment variables give the starting values).
float cam_sens_x = 1, cam_sens_y = 1;   // turn and tilt speed multipliers
int cam_invert_x, cam_invert_y;
void camera_settings_init(void) {
    static int done;
    if (done) return;
    done = 1;
    const char *s = getenv("PSO_CAM_INVERT"); cam_invert_x = s && atoi(s);
    s = getenv("PSO_CAM_INVERT_Y"); cam_invert_y = s && atoi(s);
    if (cam_follow < 0) { s = getenv("PSO_CAM_FOLLOW"); cam_follow = s && atoi(s); }
}
void camera_frame(void) {
    static int init; static float spin;
    static uint32_t last_cam;
    if (!init) {
        init = 1;
        camera_settings_init();
        const char *s = getenv("CAM_SPIN"); spin = s ? (float)atof(s) : 0;
    }
    cam_hold_prev = cam_hold;
    {   // PSO_CAM_TRACE=1: one line per tick with the camera's state, for diagnosing camera motion
        static int trace = -1;
        if (trace < 0) { const char *s = getenv("PSO_CAM_TRACE"); trace = s && atoi(s); }
        uint32_t cm = LD32(0xa48a54);
        if (trace && cm && LD32(cm) == 0xafc590u) {
            uint32_t o = cm + 0x1e0;
            const float *e = (const float *)(G + cm + 0x178), *t = (const float *)(G + cm + 0x184);
            fprintf(stderr, "[camtrace] st %u fl %x tgt %04x behind %04x yaw %04x ease %04x eye %.1f %.1f %.1f at %.1f %.1f %.1f "
                    "fy %.3f man %d hold %.3f rs %.2f %.2f btn %x\n",
                    LD32(o + 0xf8), LD32(o + 0xfc), LD32(o + 0x30) & 0xFFFF, LD32(o + 0x10c) & 0xFFFF,
                    LD32(cm + 0x194) & 0xFFFF, LD32(cm + 0x210) & 0xFFFF, e[0], e[1], e[2], t[0], t[1], t[2],
                    ((const float *)(G + 0xacbf80))[6], cam_manual, cam_hold, di_pad_axis[3], di_pad_axis[4],
                    di_pad_buttons);
        }
    }
    {
        uint32_t cm = LD32(0xa48a54);
        if (cm != last_cam || ((di_pad_buttons | di_pad_latch) & (1u << 5))) cam_manual = 0;   // new camera, or the recentre button (pad index 5: the game's L, the controller's L1)
        last_cam = cm;
    }
    if (di_pad_acquired) {   // right stick up/down: tilt, within limits
        float y = di_pad_axis[4];
        if (fabsf(y) >= 0.2f) {
            if (!cam_manual) {   // start from where the camera is now
                float fy = ((const float *)(G + 0xacbf80))[6];
                fy = fy > 1 ? 1 : fy < -1 ? -1 : fy;
                cam_hold = cam_hold_prev = asinf(fy);
                cam_manual = 1;
            }
            float r = (y > 0 ? y - 0.2f : y + 0.2f) / 0.8f;
            cam_hold += (cam_invert_y ? -r : r) * 0.035f * cam_sens_y;
            if (cam_hold < -0.35f) cam_hold = -0.35f;
            if (cam_hold > 0.8f) cam_hold = 0.8f;
        }
    }
    if (!spin && !di_pad_acquired) return;
    float x = spin ? spin : di_pad_axis[3];
    // The game slides the camera position (+0x178, x/z at +0x178/+0x180) toward where the camera
    // should be (+0x1a0/+0x1a8), so after the stick turns it the camera would keep gliding for a
    // second. While the stick turns it, and for 2 frames after (the target point the game computed
    // from the last turn), the position is put at the target point: it stops when the stick does.
    static int snap;
    if (fabsf(x) < 0.2f) {
        if (snap > 0) {
            snap--;
            uint32_t cm = LD32(0xa48a54);
            if (cm && LD32(cm) == 0xafc590u) { ST32(cm + 0x178, LD32(cm + 0x1a0)); ST32(cm + 0x180, LD32(cm + 0x1a8)); }
        }
        return;
    }
    uint32_t cam = LD32(0xa48a54);
    if (!cam) return;
    if (LD32(cam) != 0xafc590u) {
        static uint32_t warned; if (warned != LD32(cam)) { warned = LD32(cam); fprintf(stderr, "[camera] unknown camera class %08x: not turned\n", warned); }
        return;
    }
    int32_t step = (int32_t)lroundf((x > 0 ? x - 0.2f : x + 0.2f) / 0.8f * 0x300 * cam_sens_x);
    if (cam_invert_x) step = -step;
    ST32(cam + 0x210, (LD32(cam + 0x210) - (uint32_t)step) & 0xFFFF);   // yaw the camera eases toward
    ST32(cam + 0x194, LD32(cam + 0x194) - (uint32_t)step);              // current yaw
    ST32(cam + 0x178, LD32(cam + 0x1a0)); ST32(cam + 0x180, LD32(cam + 0x1a8));
    snap = 2;
}

