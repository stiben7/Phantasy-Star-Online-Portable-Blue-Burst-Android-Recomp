// user32, imm32 and gdi32: just enough of a windowing system for one game window.
// Windows keep their guest window procedure and are driven synchronously (SendMessage,
// DispatchMessage). The message queue is fed by the platform layer (input) through post_message.
// GDI text drawing is a stub for now: the game renders glyphs through ExtTextOutW into a DIB.
#include "win32_kernel.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

int screen_w = 1920, screen_h = 1080;

// ---- classes and windows -------------------------------------------------------------------
typedef struct { char name[64]; uint32_t wndproc, style, extra; } WndClass;
typedef struct { int used; uint32_t wndproc, style, exstyle, userdata, parent; int x, y, w, h, visible; char cls[64]; } Window;
static WndClass classes[32];
static int nclasses;
static Window wins[64];
#define HWND_BASE 0x000A0000u
static Window *win(uint32_t h) {
    uint32_t i = (h - HWND_BASE) / 8;
    return (h >= HWND_BASE && i < 64 && !((h - HWND_BASE) & 7) && wins[i].used) ? &wins[i] : NULL;
}
static uint32_t send(Cpu *c, uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp) {
    Window *w = win(hwnd);
    if (!w || !w->wndproc) return 0;
    uint32_t args[4] = {hwnd, msg, wp, lp};
    return call_guest_fn(c, w->wndproc, R32(ESP) - 64, 4, args);
}

static void imp_RegisterClassA(Cpu *c) {
    uint32_t wc = ARG(0);
    if (nclasses >= 32) { W32(EAX, 0); return; }
    WndClass *k = &classes[nclasses++];
    uint32_t name = LD32(wc + 0x24);
    if (name < 0x10000) snprintf(k->name, sizeof k->name, "#%u", name);
    else snprintf(k->name, sizeof k->name, "%s", GSTR(name));
    k->style = LD32(wc); k->wndproc = LD32(wc + 4); k->extra = LD32(wc + 0xC);
    fprintf(stderr, "[user] RegisterClass %s wndproc %08x\n", k->name, k->wndproc);
    W32(EAX, 0xC000u + (uint32_t)nclasses);
}

static void imp_CreateWindowExA(Cpu *c) {
    char cls[64];
    uint32_t cn = ARG(1);
    if (cn < 0x10000) snprintf(cls, sizeof cls, "#%u", cn >= 0xC001 ? (unsigned)(cn - 0xC000) : cn);
    else snprintf(cls, sizeof cls, "%s", GSTR(cn));
    WndClass *k = NULL;
    for (int i = 0; i < nclasses; i++)
        if (!strcmp(classes[i].name, cls) || (cn >= 0xC001 && cn < 0xC001 + 32 && i == (int)(cn - 0xC001))) k = &classes[i];
    int i;
    for (i = 0; i < 64 && wins[i].used; i++);
    if (i == 64) { W32(EAX, 0); return; }
    Window *w = &wins[i];
    memset(w, 0, sizeof *w);
    w->used = 1; w->exstyle = ARG(0); w->style = ARG(3); w->parent = ARG(8);
    w->x = (int32_t)ARG(4); w->y = (int32_t)ARG(5); w->w = (int32_t)ARG(6); w->h = (int32_t)ARG(7);
    if (w->x == (int32_t)0x80000000) w->x = 0;
    if (w->y == (int32_t)0x80000000) w->y = 0;
    if (w->w == (int32_t)0x80000000) w->w = screen_w;
    if (w->h == (int32_t)0x80000000) w->h = screen_h;
    w->wndproc = k ? k->wndproc : 0;
    snprintf(w->cls, sizeof w->cls, "%s", cls);
    uint32_t hwnd = HWND_BASE + 8 * (uint32_t)i;
    fprintf(stderr, "[user] CreateWindowEx class %s \"%s\" %dx%d at %d,%d style %08x -> %08x\n", cls,
            ARG(2) ? GSTR(ARG(2)) : "", w->w, w->h, w->x, w->y, w->style, hwnd);
    // WM_NCCREATE / WM_CREATE with a CREATESTRUCTA
    uint32_t cs = R32(ESP) - 0x200;
    uint32_t cs_vals[12] = {ARG(11), ARG(10), ARG(9), ARG(8), (uint32_t)w->h, (uint32_t)w->w, (uint32_t)w->y, (uint32_t)w->x, ARG(3), ARG(2), ARG(1), ARG(0)};
    for (int k2 = 0; k2 < 12; k2++) ST32(cs + 4 * (uint32_t)k2, cs_vals[k2]);
    if (w->wndproc) {
        send(c, hwnd, 0x0081, 0, cs);   // WM_NCCREATE
        if ((int32_t)send(c, hwnd, 0x0001, 0, cs) == -1) { w->used = 0; W32(EAX, 0); return; }   // WM_CREATE
    }
    W32(EAX, hwnd);
}

static void imp_DefWindowProcA(Cpu *c) { W32(EAX, ARG(1) == 0x0081 ? 1 : 0); }
static void imp_CallWindowProcA(Cpu *c) {
    uint32_t args[4] = {ARG(1), ARG(2), ARG(3), ARG(4)};
    W32(EAX, call_guest_fn(c, ARG(0), R32(ESP) - 64, 4, args));
}
static void imp_SendMessageA(Cpu *c) { W32(EAX, send(c, ARG(0), ARG(1), ARG(2), ARG(3))); }

// Message queue, filled by the platform layer.
typedef struct { uint32_t hwnd, msg, wp, lp; } QMsg;
static QMsg queue[256];
static int qhead, qtail;
static pthread_mutex_t qlock = PTHREAD_MUTEX_INITIALIZER;
void post_message(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp) {
    pthread_mutex_lock(&qlock);
    if ((qtail + 1) % 256 != qhead) { queue[qtail] = (QMsg){hwnd, msg, wp, lp}; qtail = (qtail + 1) % 256; }
    pthread_mutex_unlock(&qlock);
}
uint32_t main_hwnd(void) { for (int i = 0; i < 64; i++) if (wins[i].used && !wins[i].parent) return HWND_BASE + 8 * (uint32_t)i; return 0; }

static void imp_PeekMessageA(Cpu *c) {   // (lpMsg, hWnd, min, max, remove)
    pthread_mutex_lock(&qlock);
    int have = qhead != qtail;
    if (have) {
        QMsg m = queue[qhead];
        if (ARG(4) & 1) qhead = (qhead + 1) % 256;
        uint32_t p = ARG(0);
        ST32(p, m.hwnd); ST32(p + 4, m.msg); ST32(p + 8, m.wp); ST32(p + 12, m.lp);
        struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
        ST32(p + 16, (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000)); ST32(p + 20, 0); ST32(p + 24, 0);
    }
    pthread_mutex_unlock(&qlock);
    W32(EAX, (uint32_t)have);
}
static void imp_TranslateMessage(Cpu *c) { W32(EAX, 0); }
static void imp_DispatchMessageA(Cpu *c) {
    uint32_t p = ARG(0);
    W32(EAX, send(c, LD32(p), LD32(p + 4), LD32(p + 8), LD32(p + 12)));
}

static void imp_ShowWindow(Cpu *c) { Window *w = win(ARG(0)); int prev = w ? w->visible : 0; if (w) w->visible = ARG(1) != 0; W32(EAX, (uint32_t)prev); }
static void imp_UpdateWindow(Cpu *c) { W32(EAX, 1); }
static void imp_MoveWindow(Cpu *c) {
    Window *w = win(ARG(0));
    if (w) { w->x = (int32_t)ARG(1); w->y = (int32_t)ARG(2); w->w = (int32_t)ARG(3); w->h = (int32_t)ARG(4); }
    W32(EAX, w != NULL);
}
static void imp_SetActiveWindow(Cpu *c) { W32(EAX, ARG(0)); }
static void imp_GetWindow(Cpu *c) { W32(EAX, 0); }
static void imp_GetWindowLongA(Cpu *c) {
    Window *w = win(ARG(0)); int32_t i = (int32_t)ARG(1);
    W32(EAX, !w ? 0 : i == -4 ? w->wndproc : i == -16 ? w->style : i == -20 ? w->exstyle : i == -21 ? w->userdata : 0);
}
static void imp_SetWindowLongA(Cpu *c) {
    Window *w = win(ARG(0)); int32_t i = (int32_t)ARG(1); uint32_t v = ARG(2), old = 0;
    if (w) {
        uint32_t *f = i == -4 ? &w->wndproc : i == -16 ? &w->style : i == -20 ? &w->exstyle : i == -21 ? &w->userdata : NULL;
        if (f) { old = *f; *f = v; }
    }
    W32(EAX, old);
}
static void imp_GetWindowThreadProcessId(Cpu *c) { if (ARG(1)) ST32(ARG(1), 0x1234); W32(EAX, 1); }
static void imp_AttachThreadInput(Cpu *c) { W32(EAX, 1); }
static void put_rect(uint32_t p, int l, int t, int r, int b) { ST32(p, (uint32_t)l); ST32(p + 4, (uint32_t)t); ST32(p + 8, (uint32_t)r); ST32(p + 12, (uint32_t)b); }
static void imp_GetClientRect(Cpu *c) { Window *w = win(ARG(0)); if (!w) { W32(EAX, 0); return; } put_rect(ARG(1), 0, 0, w->w, w->h); W32(EAX, 1); }
static void imp_GetWindowRect(Cpu *c) { Window *w = win(ARG(0)); if (!w) { W32(EAX, 0); return; } put_rect(ARG(1), w->x, w->y, w->x + w->w, w->y + w->h); W32(EAX, 1); }
static void imp_ClientToScreen(Cpu *c) { Window *w = win(ARG(0)); if (w) { ST32(ARG(1), LD32(ARG(1)) + (uint32_t)w->x); ST32(ARG(1) + 4, LD32(ARG(1) + 4) + (uint32_t)w->y); } W32(EAX, 1); }
static void imp_ScreenToClient(Cpu *c) { Window *w = win(ARG(0)); if (w) { ST32(ARG(1), LD32(ARG(1)) - (uint32_t)w->x); ST32(ARG(1) + 4, LD32(ARG(1) + 4) - (uint32_t)w->y); } W32(EAX, 1); }
static void imp_IntersectRect(Cpu *c) {
    int32_t a[4], b[4];
    for (int i = 0; i < 4; i++) { a[i] = (int32_t)LD32(ARG(1) + 4 * (uint32_t)i); b[i] = (int32_t)LD32(ARG(2) + 4 * (uint32_t)i); }
    int l = a[0] > b[0] ? a[0] : b[0], t = a[1] > b[1] ? a[1] : b[1], r = a[2] < b[2] ? a[2] : b[2], bo = a[3] < b[3] ? a[3] : b[3];
    if (l >= r || t >= bo) { put_rect(ARG(0), 0, 0, 0, 0); W32(EAX, 0); return; }
    put_rect(ARG(0), l, t, r, bo); W32(EAX, 1);
}
static void imp_OffsetRect(Cpu *c) {
    uint32_t p = ARG(0);
    ST32(p, LD32(p) + ARG(1)); ST32(p + 8, LD32(p + 8) + ARG(1));
    ST32(p + 4, LD32(p + 4) + ARG(2)); ST32(p + 12, LD32(p + 12) + ARG(2));
    W32(EAX, 1);
}
static void imp_GetSystemMetrics(Cpu *c) {
    switch (ARG(0)) {
    case 0: case 16: case 78: W32(EAX, (uint32_t)screen_w); break;   // SM_CXSCREEN, SM_CXFULLSCREEN, SM_CXVIRTUALSCREEN
    case 1: case 17: case 79: W32(EAX, (uint32_t)screen_h); break;
    case 4: case 15: W32(EAX, 19); break;                            // SM_CYCAPTION, SM_CYMENU
    case 5: case 6: W32(EAX, 1); break;                              // SM_CXBORDER
    case 7: case 8: W32(EAX, 3); break;                              // SM_CXFIXEDFRAME
    case 32: case 33: W32(EAX, 4); break;                            // SM_CXFRAME
    case 80: W32(EAX, 1); break;                                     // SM_CMONITORS
    default: W32(EAX, 0); break;
    }
}
static int32_t cursor_x, cursor_y, cursor_count;
void set_cursor_pos(int x, int y) { cursor_x = x; cursor_y = y; }
static void imp_GetCursorPos(Cpu *c) { ST32(ARG(0), (uint32_t)cursor_x); ST32(ARG(0) + 4, (uint32_t)cursor_y); W32(EAX, 1); }
static void imp_SetCursorPos(Cpu *c) { cursor_x = (int32_t)ARG(0); cursor_y = (int32_t)ARG(1); W32(EAX, 1); }
static void imp_ShowCursor(Cpu *c) { cursor_count += ARG(0) ? 1 : -1; W32(EAX, (uint32_t)cursor_count); }
static void imp_SetCursor(Cpu *c) { W32(EAX, 0x00010003); }
static void imp_LoadCursorA(Cpu *c) { W32(EAX, 0x00010003); }
static void imp_LoadIconA(Cpu *c) { W32(EAX, 0x00010005); }
static void imp_GetKeyboardLayout(Cpu *c) { W32(EAX, 0x04090409); }

// ---- imm32 (no input method editor) ---------------------------------------------------------
static void ret0(Cpu *c) { W32(EAX, 0); }
static void ret1(Cpu *c) { W32(EAX, 1); }
static void imp_ImmGetConversionStatus(Cpu *c) { if (ARG(1)) ST32(ARG(1), 0); if (ARG(2)) ST32(ARG(2), 0); W32(EAX, 1); }

// ---- gdi32 (objects only; text drawing not implemented yet) ----------------------------------
static uint32_t gdi_next = 0x00200000;
static void gdi_new(Cpu *c) { W32(EAX, gdi_next += 4); }
static void imp_CreateDIBSection(Cpu *c) {   // (hdc, BITMAPINFO*, usage, void **bits, hSection, offset)
    uint32_t bi = ARG(1);
    int32_t w = (int32_t)LD32(bi + 4), h = (int32_t)LD32(bi + 8);
    uint32_t bpp = LD16(bi + 14);
    uint32_t stride = (((uint32_t)(w < 0 ? -w : w) * bpp + 31) / 32) * 4;
    uint32_t size = stride * (uint32_t)(h < 0 ? -h : h);
    uint32_t mem = virtual_alloc(0, size ? size : 1);
    if (ARG(3)) ST32(ARG(3), mem);
    fprintf(stderr, "[gdi] CreateDIBSection %dx%d %ubpp -> %08x\n", w, h, bpp, mem);
    gdi_new(c);
}
static void imp_SelectObject(Cpu *c) { W32(EAX, 0x00200004); }
static void imp_SetBkColor(Cpu *c) { W32(EAX, 0xFFFFFF); }
static void imp_SetTextColor(Cpu *c) { W32(EAX, 0); }
static void imp_GetTextExtentPoint32A(Cpu *c) {   // (hdc, str, len, SIZE*): fixed 8x16 cells until real fonts exist
    ST32(ARG(3), 8 * ARG(2)); ST32(ARG(3) + 4, 16); W32(EAX, 1);
}
static void imp_ExtTextOutW(Cpu *c) {
    static int once;
    if (!once++) fprintf(stderr, "[gdi] ExtTextOutW: text rendering not implemented yet\n");
    W32(EAX, 1);
}

const ImportDef user_imports[] = {
    {"USER32.DLL!RegisterClassA", 1, imp_RegisterClassA},
    {"USER32.DLL!CreateWindowExA", 12, imp_CreateWindowExA},
    {"USER32.DLL!DefWindowProcA", 4, imp_DefWindowProcA},
    {"USER32.DLL!CallWindowProcA", 5, imp_CallWindowProcA},
    {"USER32.DLL!SendMessageA", 4, imp_SendMessageA},
    {"USER32.DLL!PeekMessageA", 5, imp_PeekMessageA},
    {"USER32.DLL!TranslateMessage", 1, imp_TranslateMessage},
    {"USER32.DLL!DispatchMessageA", 1, imp_DispatchMessageA},
    {"USER32.DLL!ShowWindow", 2, imp_ShowWindow},
    {"USER32.DLL!UpdateWindow", 1, imp_UpdateWindow},
    {"USER32.DLL!MoveWindow", 6, imp_MoveWindow},
    {"USER32.DLL!SetActiveWindow", 1, imp_SetActiveWindow},
    {"USER32.DLL!GetWindow", 2, imp_GetWindow},
    {"USER32.DLL!GetWindowLongA", 2, imp_GetWindowLongA},
    {"USER32.DLL!SetWindowLongA", 3, imp_SetWindowLongA},
    {"USER32.DLL!GetWindowThreadProcessId", 2, imp_GetWindowThreadProcessId},
    {"USER32.DLL!AttachThreadInput", 3, imp_AttachThreadInput},
    {"USER32.DLL!GetClientRect", 2, imp_GetClientRect},
    {"USER32.DLL!GetWindowRect", 2, imp_GetWindowRect},
    {"USER32.DLL!ClientToScreen", 2, imp_ClientToScreen},
    {"USER32.DLL!ScreenToClient", 2, imp_ScreenToClient},
    {"USER32.DLL!IntersectRect", 3, imp_IntersectRect},
    {"USER32.DLL!OffsetRect", 3, imp_OffsetRect},
    {"USER32.DLL!GetSystemMetrics", 1, imp_GetSystemMetrics},
    {"USER32.DLL!GetCursorPos", 1, imp_GetCursorPos},
    {"USER32.DLL!SetCursorPos", 2, imp_SetCursorPos},
    {"USER32.DLL!ShowCursor", 1, imp_ShowCursor},
    {"USER32.DLL!SetCursor", 1, imp_SetCursor},
    {"USER32.DLL!LoadCursorA", 2, imp_LoadCursorA},
    {"USER32.DLL!LoadIconA", 2, imp_LoadIconA},
    {"USER32.DLL!GetKeyboardLayout", 1, imp_GetKeyboardLayout},
    {"IMM32.DLL!ImmDisableIME", 1, ret1},
    {"IMM32.DLL!ImmGetCandidateListW", 4, ret0},
    {"IMM32.DLL!ImmGetCompositionStringW", 4, ret0},
    {"IMM32.DLL!ImmGetConversionStatus", 3, imp_ImmGetConversionStatus},
    {"IMM32.DLL!ImmGetDefaultIMEWnd", 1, ret0},
    {"IMM32.DLL!ImmGetDescriptionW", 3, ret0},
    {"IMM32.DLL!ImmGetOpenStatus", 1, ret0},
    {"IMM32.DLL!ImmNotifyIME", 4, ret1},
    {"IMM32.DLL!ImmReleaseContext", 2, ret1},
    {"IMM32.DLL!ImmSetCandidateWindow", 2, ret1},
    {"IMM32.DLL!ImmSetCompositionWindow", 2, ret1},
    {"IMM32.DLL!ImmSetConversionStatus", 3, ret1},
    {"IMM32.DLL!ImmSetOpenStatus", 2, ret1},
    {"GDI32.DLL!CreateCompatibleDC", 1, gdi_new},
    {"GDI32.DLL!CreateDIBSection", 6, imp_CreateDIBSection},
    {"GDI32.DLL!CreateFontA", 14, gdi_new},
    {"GDI32.DLL!DeleteDC", 1, ret1},
    {"GDI32.DLL!DeleteObject", 1, ret1},
    {"GDI32.DLL!GetStockObject", 1, gdi_new},
    {"GDI32.DLL!SelectObject", 2, imp_SelectObject},
    {"GDI32.DLL!SetBkColor", 2, imp_SetBkColor},
    {"GDI32.DLL!SetMapMode", 2, ret1},
    {"GDI32.DLL!SetTextAlign", 2, ret0},
    {"GDI32.DLL!SetTextColor", 2, imp_SetTextColor},
    {"GDI32.DLL!GetTextExtentPoint32A", 4, imp_GetTextExtentPoint32A},
    {"GDI32.DLL!ExtTextOutW", 8, imp_ExtTextOutW},
    {0, 0, 0},
};

// ---- platform input ---------------------------------------------------------------------------
// Pointer in client coordinates of the main window; button 0 = move only, 1 = left (down/up).
extern uint8_t di_mouse_buttons[8];
void input_pointer(int cx, int cy, int button, int down) {
    uint32_t h = main_hwnd();
    Window *w = h ? win(h) : NULL;
    cursor_x = cx + (w ? w->x : 0); cursor_y = cy + (w ? w->y : 0);
    uint32_t lp = (uint32_t)(cx & 0xFFFF) | (uint32_t)(cy & 0xFFFF) << 16;
    if (!h) return;
    if (button == 1) {
        di_mouse_buttons[0] = down ? 0x80 : 0;
        post_message(h, down ? 0x0201 : 0x0202, down ? 1 : 0, lp);   // WM_LBUTTONDOWN / UP
    } else post_message(h, 0x0200, di_mouse_buttons[0] ? 1 : 0, lp);   // WM_MOUSEMOVE
}
// Keyboard: DirectInput state + WM_KEYDOWN/UP (+ WM_CHAR for text) to the main window.
extern uint8_t di_keys[256], di_keys_latch[256];
void input_key(int dik, int vk, int ch, int down) {
    if (dik > 0 && dik < 256) { di_keys[dik] = down ? 0x80 : 0; if (down) di_keys_latch[dik] = 0x80; }
    uint32_t h = main_hwnd();
    if (!h) return;
    uint32_t lp = 1u | (uint32_t)(dik & 0x7F) << 16 | (dik & 0x80 ? 1u << 24 : 0) | (down ? 0 : 0xC0000000u);
    if (vk) post_message(h, down ? 0x0100 : 0x0101, (uint32_t)vk, lp);
    if (down && ch) post_message(h, 0x0102, (uint32_t)ch, lp);
}
