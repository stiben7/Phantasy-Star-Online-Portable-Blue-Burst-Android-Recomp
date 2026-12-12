// DirectInput 8: keyboard and mouse devices fed from host-side state (set by the platform layer).
// No game controllers are enumerated yet.
#include <time.h>
#include "com.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint8_t di_keys[256];                         // DIK_* scan codes, 0x80 = down
uint8_t di_keys_latch[256];                   // pressed since the last poll (a tap shorter than a frame)
uint64_t di_keys_until[256];                  // a tap stays down until this time (ms), so menus see it
int32_t di_mouse_dx, di_mouse_dy, di_mouse_dz;
uint8_t di_mouse_buttons[8];

#define DI_OK 0u
#define DIERR_NOTFOUND 0x80070002u
#define RET(v) do { W32(EAX, (v)); return; } while (0)
enum { DEV_KEYBOARD = 1, DEV_MOUSE = 2 };
typedef struct { int kind, refs, acquired; } DiDevice;

static void qi(Cpu *c) { if (ARG(2)) ST32(ARG(2), 0); RET(E_NOINTERFACE); }
static void ok(Cpu *c) { RET(DI_OK); }
static void addref(Cpu *c) { RET(2); }
static void release(Cpu *c) { RET(1); }

static void dev_GetCapabilities(Cpu *c) {
    DiDevice *d = com_host(ARG(0)); uint32_t p = ARG(1);
    uint32_t sz = LD32(p);
    memset(G + p + 4, 0, sz > 4 ? sz - 4 : 0);
    ST32(p + 4, 1);                                       // DIDC_ATTACHED
    ST32(p + 8, d->kind == DEV_KEYBOARD ? 0x13 : 0x12);   // DI8DEVTYPE_KEYBOARD / MOUSE
    ST32(p + 12, d->kind == DEV_MOUSE ? 3 : 0);           // axes
    ST32(p + 16, d->kind == DEV_MOUSE ? 3 : 128);         // buttons
    RET(DI_OK);
}
static void dev_Acquire(Cpu *c) { DiDevice *d = com_host(ARG(0)); d->acquired = 1; RET(DI_OK); }
static void dev_Unacquire(Cpu *c) { DiDevice *d = com_host(ARG(0)); d->acquired = 0; RET(DI_OK); }
static void dev_GetDeviceState(Cpu *c) {
    DiDevice *d = com_host(ARG(0)); uint32_t n = ARG(1), p = ARG(2);
    memset(G + p, 0, n);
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
static void dev_GetDeviceData(Cpu *c) { if (ARG(3)) ST32(ARG(3), 0); RET(DI_OK); }   // no buffered events yet
static void dev_GetProperty(Cpu *c) { RET(DIERR_NOTFOUND); }
static void dev_GetDeviceInfo(Cpu *c) { RET(DI_OK); }

#define M(n, a, f) {#n, a, f}
static const ComMethod device_m[] = {
    M(QueryInterface, 3, qi), M(AddRef, 1, addref), M(Release, 1, release), M(GetCapabilities, 2, dev_GetCapabilities),
    M(EnumObjects, 4, ok), M(GetProperty, 3, dev_GetProperty), M(SetProperty, 3, ok), M(Acquire, 1, dev_Acquire),
    M(Unacquire, 1, dev_Unacquire), M(GetDeviceState, 3, dev_GetDeviceState), M(GetDeviceData, 5, dev_GetDeviceData),
    M(SetDataFormat, 2, ok), M(SetEventNotification, 2, ok), M(SetCooperativeLevel, 3, ok), M(GetObjectInfo, 4, NULL),
    M(GetDeviceInfo, 2, dev_GetDeviceInfo), M(RunControlPanel, 3, ok), M(Initialize, 4, ok), M(CreateEffect, 5, NULL),
    M(EnumEffects, 4, ok), M(GetEffectInfo, 3, NULL), M(GetForceFeedbackState, 2, NULL), M(SendForceFeedbackCommand, 2, ok),
    M(EnumCreatedEffectObjects, 4, ok), M(Escape, 2, NULL), M(Poll, 1, ok), M(SendDeviceData, 5, ok),
    M(EnumEffectsInFile, 5, ok), M(WriteEffectToFile, 5, NULL), M(BuildActionMap, 4, NULL), M(SetActionMap, 4, NULL),
    M(GetImageInfo, 2, NULL)};
_Static_assert(sizeof device_m / sizeof *device_m == 32, "IDirectInputDevice8A has 32 methods");
static ComClass cls_device = {"DINPUT8!IDirectInputDevice8A", 32, device_m, 0};

static void di_CreateDevice(Cpu *c) {   // (rguid, lplpDevice, pUnkOuter)
    uint32_t g = LD32(ARG(1));
    int kind = g == 0x6F1D2B61u ? DEV_KEYBOARD : g == 0x6F1D2B60u ? DEV_MOUSE : 0;
    if (!kind) { fprintf(stderr, "[dinput] CreateDevice for unknown GUID %08x\n", g); ST32(ARG(2), 0); RET(DIERR_NOTFOUND); }
    DiDevice *d = calloc(1, sizeof *d);
    d->kind = kind; d->refs = 1;
    fprintf(stderr, "[dinput] CreateDevice %s\n", kind == DEV_KEYBOARD ? "keyboard" : "mouse");
    ST32(ARG(2), com_new(&cls_device, d));
    RET(DI_OK);
}
static void di_EnumDevices(Cpu *c) { RET(DI_OK); }   // no game controllers yet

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
