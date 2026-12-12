// user32, imm32 and gdi32: just enough of a windowing system for one game window.
// Windows keep their guest window procedure and are driven synchronously (SendMessage,
// DispatchMessage). The message queue is fed by the platform layer (input) through post_message.
// GDI text drawing is a stub for now: the game renders glyphs through ExtTextOutW into a DIB.
#include "win32_kernel.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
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
// The game's text-field widgets run every frame while a field has focus (recomp/probes.txt): that
// is how the platform layer knows to show the soft keyboard.
void (*text_input_hook)(int active);
static unsigned frame_no, field_frame;
static int field_seen, text_active;
// The lobby/game chat bar (created from 0x7135DE) is a text field that is live whenever chat is
// possible; it does not open the keyboard by itself. Fields are told apart by their object (ECX).
static uint32_t chat_obj[8];
static int is_chat(uint32_t o) { for (int i = 0; i < 8; i++) if (chat_obj[i] == o) return 1; return 0; }
void camera_follow_probe(Cpu *c);
void probe_hit(Cpu *c, uint32_t fn) {
    uint32_t obj = R32(ECX);
    if (fn == 0x4D7A1C) { camera_follow_probe(c); return; }
    if (fn == 0x72EBFC) {   // a field is created
        uint32_t caller = LD32(R32(ESP));
        for (int i = 0; i < 8; i++) if (chat_obj[i] == obj) chat_obj[i] = 0;
        if (caller == 0x7135DE) { for (int i = 0; i < 8; i++) if (!chat_obj[i]) { chat_obj[i] = obj; break; } }
        if (getenv("DI_TRACE")) fprintf(stderr, "[ime] text field %08x created by %08x%s\n", obj, caller, caller == 0x7135DE ? " (chat)" : "");
        return;
    }
    if (fn == 0x72F4A8 && !is_chat(obj)) { field_frame = frame_no; field_seen = 1; }   // the field being edited handles input
}
void imp_ImmGetContext(Cpu *c) { W32(EAX, 0); }
static void text_input_frame(void) {
    frame_no++;
    int act = field_seen && frame_no - field_frame <= 4;
    if (act != text_active) { text_active = act; if (text_input_hook) text_input_hook(act); }
}
static void imp_ImmGetConversionStatus(Cpu *c) { if (ARG(1)) ST32(ARG(1), 0); if (ARG(2)) ST32(ARG(2), 0); W32(EAX, 1); }

// ---- gdi32: memory DCs, DIB sections and fonts; text through the host rasterizer --------------
// The game draws one character at a time into a 32bpp DIB (white on black, top-left aligned) and
// copies the rows into its glyph textures.
#include "text_raster.h"
int (*text_measure)(const FontDesc *f, const uint16_t *s, int n, int *cell_h);
void (*text_draw)(const FontDesc *f, const uint16_t *s, int n, uint8_t *alpha, int bw, int bh, int x, int y);

enum { GDI_FREE, GDI_DC, GDI_BITMAP, GDI_FONT, GDI_STOCK, NGDI = 256 };
typedef struct {
    int type;
    uint32_t bitmap, font, text, bk, align, bkmode;   // DC
    uint32_t bits, stride; int32_t w, h, bpp;          // bitmap (h > 0 = bottom-up)
    FontDesc fd;                                       // font
} GdiObj;
static GdiObj gdi[NGDI];
static pthread_mutex_t gdi_lock = PTHREAD_MUTEX_INITIALIZER;
#define GDI_BASE 0x00200000u
static uint32_t gdi_alloc(int type) {
    pthread_mutex_lock(&gdi_lock);
    for (int i = 1; i < NGDI; i++) if (!gdi[i].type) {
        memset(&gdi[i], 0, sizeof gdi[i]); gdi[i].type = type;
        pthread_mutex_unlock(&gdi_lock);
        return GDI_BASE + 4u * (uint32_t)i;
    }
    pthread_mutex_unlock(&gdi_lock);
    fprintf(stderr, "[gdi] out of objects\n");
    return 0;
}
static GdiObj *gobj(uint32_t h, int type) {
    uint32_t i = (h - GDI_BASE) / 4;
    if (h < GDI_BASE || i >= NGDI || (h & 3) || gdi[i].type != type) return NULL;
    return &gdi[i];
}
static void imp_CreateCompatibleDC(Cpu *c) {
    uint32_t h = gdi_alloc(GDI_DC); GdiObj *d = gobj(h, GDI_DC);
    if (d) { d->bkmode = 2; d->bk = 0xFFFFFF; d->text = 0; }   // OPAQUE, white background, black text
    W32(EAX, h);
}
static void imp_DeleteObject(Cpu *c) {
    uint32_t i = (ARG(0) - GDI_BASE) / 4;
    if (ARG(0) >= GDI_BASE && i < NGDI && gdi[i].type != GDI_STOCK) {
        if (gdi[i].type == GDI_BITMAP && gdi[i].bits) guest_free(gdi[i].bits);
        gdi[i].type = GDI_FREE;
    }
    W32(EAX, 1);
}
static void imp_GetStockObject(Cpu *c) {
    static uint32_t stock[32];
    uint32_t k = ARG(0) & 31;
    if (!stock[k]) {
        stock[k] = gdi_alloc(GDI_STOCK);
    }
    W32(EAX, stock[k]);
}
static void imp_CreateDIBSection(Cpu *c) {   // (hdc, BITMAPINFO*, usage, void **bits, hSection, offset)
    uint32_t bi = ARG(1);
    int32_t w = (int32_t)LD32(bi + 4), h = (int32_t)LD32(bi + 8);
    int32_t bpp = LD16(bi + 14);
    uint32_t stride = (((uint32_t)(w < 0 ? -w : w) * (uint32_t)bpp + 31) / 32) * 4;
    uint32_t size = stride * (uint32_t)(h < 0 ? -h : h);
    uint32_t mem = guest_alloc(size ? size : 1);
    if (ARG(3)) ST32(ARG(3), mem);
    uint32_t hb = gdi_alloc(GDI_BITMAP); GdiObj *b = gobj(hb, GDI_BITMAP);
    if (b) { b->bits = mem; b->stride = stride; b->w = w; b->h = h; b->bpp = bpp; }
    fprintf(stderr, "[gdi] CreateDIBSection %dx%d %dbpp -> %08x\n", w, h, bpp, mem);
    W32(EAX, hb);
}
static void imp_CreateFontA(Cpu *c) {   // (height, width, esc, orient, weight, italic, underline, strike, charset, ..., face)
    uint32_t h = gdi_alloc(GDI_FONT); GdiObj *f = gobj(h, GDI_FONT);
    if (f) {
        f->fd.height = (int32_t)ARG(0); f->fd.weight = (int32_t)ARG(4); f->fd.italic = ARG(5) != 0; f->fd.charset = (int32_t)ARG(8);
        if (ARG(13)) snprintf(f->fd.face, sizeof f->fd.face, "%s", GSTR(ARG(13)));
        fprintf(stderr, "[gdi] CreateFont height %d weight %d charset %d face \"%s\" -> %08x\n", f->fd.height, f->fd.weight, f->fd.charset, f->fd.face, h);
    }
    W32(EAX, h);
}
static void imp_SelectObject(Cpu *c) {
    GdiObj *d = gobj(ARG(0), GDI_DC);
    uint32_t h = ARG(1), old = 0;
    if (d) {
        if (gobj(h, GDI_BITMAP)) { old = d->bitmap; d->bitmap = h; }
        else if (gobj(h, GDI_FONT)) { old = d->font; d->font = h; }
        else old = h;
    }
    W32(EAX, old ? old : h);
}
static void imp_SetBkColor(Cpu *c) { GdiObj *d = gobj(ARG(0), GDI_DC); uint32_t o = d ? d->bk : 0; if (d) d->bk = ARG(1); W32(EAX, o); }
static void imp_SetTextColor(Cpu *c) { GdiObj *d = gobj(ARG(0), GDI_DC); uint32_t o = d ? d->text : 0; if (d) d->text = ARG(1); W32(EAX, o); }
static void imp_SetTextAlign(Cpu *c) { GdiObj *d = gobj(ARG(0), GDI_DC); uint32_t o = d ? d->align : 0; if (d) d->align = ARG(1); W32(EAX, o); }
static const FontDesc *dc_font(GdiObj *d) {
    static const FontDesc def = {16, 400, 0, 0, ""};
    GdiObj *f = d ? gobj(d->font, GDI_FONT) : NULL;
    return f ? &f->fd : &def;
}
static void imp_GetTextExtentPoint32A(Cpu *c) {   // (hdc, str, len, SIZE*)
    const FontDesc *f = dc_font(gobj(ARG(0), GDI_DC));
    int n = (int)ARG(2), cell = f->height > 0 ? f->height : -f->height, w = 0;
    uint16_t s[256];
    if (n > 256) n = 256;
    for (int i = 0; i < n; i++) s[i] = *(uint8_t *)(G + ARG(1) + (uint32_t)i);
    if (text_measure) w = text_measure(f, s, n, &cell);
    else w = n * cell / 2;
    ST32(ARG(3), (uint32_t)w); ST32(ARG(3) + 4, (uint32_t)cell);
    W32(EAX, 1);
}
static void put_px(GdiObj *b, int x, int y, uint32_t rgb) {   // rgb as COLORREF 0x00BBGGRR
    int h = b->h < 0 ? -b->h : b->h;
    if (x < 0 || y < 0 || x >= b->w || y >= h || b->bpp != 32) return;
    int row = b->h > 0 ? h - 1 - y : y;
    ST32(b->bits + (uint32_t)row * b->stride + 4u * (uint32_t)x, ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF));
}
static uint32_t get_px(GdiObj *b, int x, int y) {
    int h = b->h < 0 ? -b->h : b->h;
    int row = b->h > 0 ? h - 1 - y : y;
    uint32_t v = LD32(b->bits + (uint32_t)row * b->stride + 4u * (uint32_t)x);
    return ((v & 0xFF) << 16) | (v & 0xFF00) | ((v >> 16) & 0xFF);
}
static uint32_t mix(uint32_t a, uint32_t b, unsigned t) {   // t/255 of b over a
    uint32_t r = 0;
    for (int s = 0; s < 24; s += 8) r |= ((((a >> s) & 0xFF) * (255 - t) + ((b >> s) & 0xFF) * t + 127) / 255) << s;
    return r;
}
static void imp_ExtTextOutW(Cpu *c) {   // (hdc, x, y, options, RECT*, str, count, dx)
    GdiObj *d = gobj(ARG(0), GDI_DC), *b = d ? gobj(d->bitmap, GDI_BITMAP) : NULL;
    if (!b || b->bpp != 32) { W32(EAX, 1); return; }
    int x = (int32_t)ARG(1), y = (int32_t)ARG(2), n = (int)ARG(6);
    int bw = b->w, bh = b->h < 0 ? -b->h : b->h;
    if ((ARG(3) & 2) && ARG(4)) {   // ETO_OPAQUE
        int l = (int32_t)LD32(ARG(4)), t = (int32_t)LD32(ARG(4) + 4), r = (int32_t)LD32(ARG(4) + 8), bo = (int32_t)LD32(ARG(4) + 12);
        for (int yy = t; yy < bo; yy++) for (int xx = l; xx < r; xx++) put_px(b, xx, yy, d->bk);
    }
    if (n <= 0 || !ARG(5)) { W32(EAX, 1); return; }
    if (n > 256) n = 256;
    uint16_t s[256];
    for (int i = 0; i < n; i++) s[i] = LD16(ARG(5) + 2u * (uint32_t)i);
    const FontDesc *f = dc_font(d);
    int cell = f->height > 0 ? f->height : -f->height;
    int tw = text_measure ? text_measure(f, s, n, &cell) : 0;
    uint8_t *a = calloc((size_t)bw * (size_t)bh, 1);
    if (text_draw) text_draw(f, s, n, a, bw, bh, x, y);
    for (int yy = 0; yy < bh; yy++)
        for (int xx = 0; xx < bw; xx++) {
            int inbox = xx >= x && xx < x + tw && yy >= y && yy < y + cell;
            unsigned t = a[yy * bw + xx];
            if (!t && !(inbox && d->bkmode == 2)) continue;
            uint32_t under = d->bkmode == 2 && inbox ? d->bk : get_px(b, xx, yy);
            put_px(b, xx, yy, mix(under, d->text, t));
        }
    free(a);
    W32(EAX, 1);
}
static void imp_SetBkMode(Cpu *c) { GdiObj *d = gobj(ARG(0), GDI_DC); uint32_t o = d ? d->bkmode : 0; if (d) d->bkmode = ARG(1); W32(EAX, o); }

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
    {"GDI32.DLL!CreateCompatibleDC", 1, imp_CreateCompatibleDC},
    {"GDI32.DLL!CreateDIBSection", 6, imp_CreateDIBSection},
    {"GDI32.DLL!CreateFontA", 14, imp_CreateFontA},
    {"GDI32.DLL!DeleteDC", 1, ret1},
    {"GDI32.DLL!DeleteObject", 1, imp_DeleteObject},
    {"GDI32.DLL!GetStockObject", 1, imp_GetStockObject},
    {"GDI32.DLL!SelectObject", 2, imp_SelectObject},
    {"GDI32.DLL!SetBkColor", 2, imp_SetBkColor},
    {"GDI32.DLL!SetMapMode", 2, ret1},
    {"GDI32.DLL!SetTextAlign", 2, imp_SetTextAlign},
    {"GDI32.DLL!SetBkMode", 2, imp_SetBkMode},
    {"GDI32.DLL!SetTextColor", 2, imp_SetTextColor},
    {"GDI32.DLL!GetTextExtentPoint32A", 4, imp_GetTextExtentPoint32A},
    {"GDI32.DLL!ExtTextOutW", 8, imp_ExtTextOutW},
    {0, 0, 0},
};

// ---- platform input ---------------------------------------------------------------------------
// Pointer in client coordinates of the main window; button 0 = move only, 1 = left (down/up).
extern uint8_t di_mouse_buttons[8];
extern int32_t di_mouse_dx, di_mouse_dy;
// A touch moves the cursor and presses in the same instant; the game would act on whatever was
// highlighted before the move. So a press waits two frames after the move, and a release waits
// until the press has been held for two frames (input_frame runs this clock).
static int press_wait = -1, release_wait = -1, press_held;
static uint32_t press_lp;
static void mouse_button(int down) {
    uint32_t h = main_hwnd();
    di_mouse_buttons[0] = down ? 0x80 : 0;
    if (h) post_message(h, down ? 0x0201 : 0x0202, down ? 1 : 0, press_lp);   // WM_LBUTTONDOWN / UP
}
static void pointer_frame(void) {
    if (press_wait > 0 && --press_wait == 0) { press_wait = -1; mouse_button(1); press_held = 0; }
    else if (press_wait < 0 && di_mouse_buttons[0]) press_held++;
    if (release_wait >= 0 && press_wait < 0 && press_held >= 2) { release_wait = -1; mouse_button(0); }
}
void input_pointer(int cx, int cy, int button, int down) {
    uint32_t h = main_hwnd();
    Window *w = h ? win(h) : NULL;
    int nx = cx + (w ? w->x : 0), ny = cy + (w ? w->y : 0);
    di_mouse_dx += nx - cursor_x; di_mouse_dy += ny - cursor_y;   // DirectInput mice report motion
    cursor_x = nx; cursor_y = ny;
    uint32_t lp = (uint32_t)(cx & 0xFFFF) | (uint32_t)(cy & 0xFFFF) << 16;
    if (!h) return;
    press_lp = lp;
    if (button == 1) {
        if (down) { press_wait = 2; release_wait = -1; }
        else release_wait = 0;
    } else post_message(h, 0x0200, di_mouse_buttons[0] ? 1 : 0, lp);   // WM_MOUSEMOVE
}
static uint32_t char_q[64], char_lp[64];
static int char_head, char_tail;
// Keyboard: DirectInput state + WM_KEYDOWN/UP (+ WM_CHAR for text) to the main window.
extern uint8_t di_keys[256], di_keys_latch[256];
extern uint64_t di_keys_until[256];
void input_key(int dik, int vk, int ch, int down) {
    if (dik > 0 && dik < 256) {
        di_keys[dik] = down ? 0x80 : 0;
        if (down) {
            struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
            di_keys_latch[dik] = 0x80;
            di_keys_until[dik] = (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000 + 80;
        }
    }
    uint32_t h = main_hwnd();
    if (!h) return;
    uint32_t lp = 1u | (uint32_t)(dik & 0x7F) << 16 | (dik & 0x80 ? 1u << 24 : 0) | (down ? 0 : 0xC0000000u);
    if (vk) post_message(h, down ? 0x0100 : 0x0101, (uint32_t)vk, lp);
    if (down && ch) {   // the game keeps one character per frame: queue them, input_frame releases one
        pthread_mutex_lock(&qlock);
        if ((char_tail + 1) % 64 != char_head) { char_q[char_tail] = (uint32_t)ch; char_lp[char_tail] = lp; char_tail = (char_tail + 1) % 64; }
        pthread_mutex_unlock(&qlock);
    }
}
void mem_dump_check(void);
void camera_frame(void);
void input_frame(void) {   // called once per Present
    mem_dump_check();
    camera_frame();
    text_input_frame();
    pointer_frame();
    uint32_t h = main_hwnd();
    pthread_mutex_lock(&qlock);
    int have = char_head != char_tail;
    uint32_t ch = have ? char_q[char_head] : 0, lp = have ? char_lp[char_head] : 0;
    if (have) char_head = (char_head + 1) % 64;
    pthread_mutex_unlock(&qlock);
    if (have && h) post_message(h, 0x0102, ch, lp);
}
