// Direct3D 8 front end: IDirect3D8, IDirect3DDevice8 and resources as guest COM objects.
// Resource data lives in guest memory (Lock returns plain pointers); the GL back end uploads it.
#include "d3d8_impl.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int screen_w, screen_h;
Device *g_dev;
int d3d_trace;

#define D3DERR_NOTAVAILABLE 0x8876086Au
#define D3DERR_INVALIDCALL 0x8876086Cu
#define RET(v) do { W32(EAX, (v)); return; } while (0)
static float f32a(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
static uint32_t u32f(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }

// ---- formats ----------------------------------------------------------------------------------
int fmt_is_block(uint32_t f) { return f == FMT_DXT1 || f == FMT_DXT2 || f == FMT_DXT3 || f == FMT_DXT4 || f == FMT_DXT5; }
int fmt_bytes(uint32_t f) {
    switch (f) {
    case FMT_A8R8G8B8: case FMT_X8R8G8B8: case FMT_D32: case FMT_D24S8: case FMT_D24X8: case FMT_D24X4S4: case FMT_INDEX32: return 4;
    case FMT_R8G8B8: return 3;
    case FMT_R5G6B5: case FMT_X1R5G5B5: case FMT_A1R5G5B5: case FMT_A4R4G4B4: case FMT_X4R4G4B4: case FMT_A8L8:
    case FMT_D16: case FMT_D16_LOCKABLE: case FMT_D15S1: case FMT_INDEX16: return 2;
    case FMT_A8: case FMT_P8: case FMT_L8: return 1;
    default: return 0;
    }
}
static void level_layout(uint32_t fmt, int w, int h, uint32_t *pitch, uint32_t *size) {
    if (fmt_is_block(fmt)) {
        uint32_t bs = fmt == FMT_DXT1 ? 8 : 16;
        *pitch = (uint32_t)((w + 3) / 4) * bs;
        *size = *pitch * (uint32_t)((h + 3) / 4);
    } else {
        int b = fmt_bytes(fmt); if (!b) b = 4;
        *pitch = (uint32_t)(w * b);
        *size = *pitch * (uint32_t)h;
    }
}

// ---- generic IUnknown pieces -----------------------------------------------------------------
static void com_QueryInterface(Cpu *c) { if (ARG(2)) ST32(ARG(2), 0); RET(E_NOINTERFACE); }
static void ret_ok(Cpu *c) { RET(S_OK); }

// ---- resources ---------------------------------------------------------------------------------
static ComClass cls_texture, cls_cubetexture, cls_vb, cls_ib, cls_surface;

static Resource *res_new(int type, ComClass *cls) {
    Resource *r = calloc(1, sizeof *r);
    r->type = type; r->refs = 1;
    r->guest = com_new(cls, r);
    return r;
}
void gl_interp_forget(void *p);
static void res_destroy(Resource *r) {
    gl_interp_forget(r);
    for (int f = 0; f < 6; f++)
        for (int l = 0; l < 16; l++)
            if (r->surf[f][l]) { Surface *s = com_host(r->surf[f][l]); com_free(r->surf[f][l]); free(s); }
    gl_release_resource(r);
    if (r->mem) guest_free(r->mem);
    com_free(r->guest);
    if (g_dev) {
        for (int i = 0; i < 8; i++) if (g_dev->tex[i] == r) g_dev->tex[i] = NULL;
        for (int i = 0; i < 16; i++) if (g_dev->stream[i] == r) g_dev->stream[i] = NULL;
        if (g_dev->indices == r) g_dev->indices = NULL;
    }
    free(r);
}
static void res_AddRef(Cpu *c) { Resource *r = com_host(ARG(0)); RET(r ? (uint32_t)++r->refs : 0); }
static void res_Release(Cpu *c) {
    Resource *r = com_host(ARG(0));
    if (!r) RET(0);
    int n = --r->refs;
    if (n == 0) res_destroy(r);
    RET((uint32_t)(n < 0 ? 0 : n));
}
static void res_GetDevice(Cpu *c) { if (g_dev) { g_dev->refs++; ST32(ARG(1), g_dev->guest); } RET(S_OK); }
static void res_GetPriority(Cpu *c) { RET(0); }
static void res_SetPriority(Cpu *c) { RET(0); }
static void res_GetType(Cpu *c) { Resource *r = com_host(ARG(0)); RET(r ? (uint32_t)r->type : 0); }
static void res_PreLoad(Cpu *c) {}
static void res_GetLOD(Cpu *c) { RET(0); }
static void res_GetLevelCount(Cpu *c) { Resource *r = com_host(ARG(0)); RET(r ? (uint32_t)r->levels : 0); }
static void res_SetPrivateData(Cpu *c) { RET(S_OK); }
static void res_GetPrivateData(Cpu *c) { RET(0x88760866u); }   // D3DERR_NOTFOUND

static Resource *texture_new(ComClass *cls, int type, int w, int h, int levels, int faces, uint32_t usage, uint32_t fmt, uint32_t pool) {
    if (levels == 0) { int m = w > h ? w : h; levels = 1; while (m > 1) { m >>= 1; levels++; } }
    if (levels > 16) levels = 16;
    Resource *r = res_new(type, cls);
    r->width = w; r->height = h; r->levels = levels; r->faces = faces;
    r->usage = usage; r->format = fmt; r->pool = pool;
    uint32_t total = 0;
    for (int f = 0; f < faces; f++)
        for (int l = 0; l < levels; l++) {
            int lw = w >> l, lh = h >> l; if (lw < 1) lw = 1; if (lh < 1) lh = 1;
            uint32_t pitch, size;
            level_layout(fmt, lw, lh, &pitch, &size);
            r->level_off[f][l] = total; r->level_pitch[l] = pitch;
            total += (size + 15) & ~15u;
        }
    r->size = total;
    r->mem = guest_alloc(total);
    memset(G + r->mem, 0, total);
    r->dirty = 1;
    return r;
}

static Surface *surface_of(Resource *r, int face, int level) {
    if (!r->surf[face][level]) {
        Surface *s = calloc(1, sizeof *s);
        s->parent = r; s->face = face; s->level = level; s->refs = 0;
        s->width = r->width >> level; s->height = r->height >> level;
        if (s->width < 1) s->width = 1;
        if (s->height < 1) s->height = 1;
        s->format = r->format; s->usage = r->usage;
        s->guest = com_new(&cls_surface, s);
        r->surf[face][level] = s->guest;
    }
    return com_host(r->surf[face][level]);
}

uint32_t surface_mem(Surface *s, uint32_t *pitch) {
    Resource *r = s->parent ? s->parent : s->own;
    if (!r) return 0;
    if (pitch) *pitch = s->parent ? r->level_pitch[s->level] : r->level_pitch[0];
    return r->mem + (s->parent ? r->level_off[s->face][s->level] : 0);
}

static void fill_surface_desc(uint32_t p, uint32_t fmt, int type, uint32_t usage, uint32_t pool, uint32_t size, int w, int h) {
    ST32(p, fmt); ST32(p + 4, (uint32_t)type); ST32(p + 8, usage); ST32(p + 12, pool);
    ST32(p + 16, size); ST32(p + 20, 0); ST32(p + 24, (uint32_t)w); ST32(p + 28, (uint32_t)h);
}

static void lock_rect_out(uint32_t out, uint32_t base, uint32_t pitch, uint32_t fmt, uint32_t rect) {
    uint32_t p = base;
    if (rect) {
        int x = (int)LD32(rect), y = (int)LD32(rect + 4);
        if (fmt_is_block(fmt)) p += (uint32_t)(y / 4) * pitch + (uint32_t)(x / 4) * (fmt == FMT_DXT1 ? 8 : 16);
        else p += (uint32_t)y * pitch + (uint32_t)x * (uint32_t)fmt_bytes(fmt);
    }
    ST32(out, pitch); ST32(out + 4, p);
}

// IDirect3DTexture8
static void tex_GetLevelDesc(Cpu *c) {
    Resource *r = com_host(ARG(0)); uint32_t l = ARG(1);
    if (!r || l >= (uint32_t)r->levels) RET(D3DERR_INVALIDCALL);
    int w = r->width >> l, h = r->height >> l; if (w < 1) w = 1; if (h < 1) h = 1;
    uint32_t pitch, size; level_layout(r->format, w, h, &pitch, &size);
    fill_surface_desc(ARG(2), r->format, RT_SURFACE, r->usage, r->pool, size, w, h);
    RET(S_OK);
}
static void tex_GetSurfaceLevel(Cpu *c) {
    Resource *r = com_host(ARG(0)); uint32_t l = ARG(1);
    if (!r || l >= (uint32_t)r->levels) RET(D3DERR_INVALIDCALL);
    Surface *s = surface_of(r, 0, (int)l);
    s->refs++; r->refs++;
    ST32(ARG(2), s->guest);
    RET(S_OK);
}
static void tex_LockRect(Cpu *c) {
    Resource *r = com_host(ARG(0)); uint32_t l = ARG(1);
    if (!r || l >= (uint32_t)r->levels) RET(D3DERR_INVALIDCALL);
    lock_rect_out(ARG(2), r->mem + r->level_off[0][l], r->level_pitch[l], r->format, ARG(3));
    RET(S_OK);
}
static void tex_UnlockRect(Cpu *c) { Resource *r = com_host(ARG(0)); if (r) r->dirty = 1; RET(S_OK); }
static void tex_AddDirtyRect(Cpu *c) { Resource *r = com_host(ARG(0)); if (r) r->dirty = 1; RET(S_OK); }

// IDirect3DCubeTexture8
static void cube_GetCubeMapSurface(Cpu *c) {
    Resource *r = com_host(ARG(0)); uint32_t f = ARG(1), l = ARG(2);
    if (!r || f >= 6 || l >= (uint32_t)r->levels) RET(D3DERR_INVALIDCALL);
    Surface *s = surface_of(r, (int)f, (int)l);
    s->refs++; r->refs++;
    ST32(ARG(3), s->guest);
    RET(S_OK);
}
static void cube_LockRect(Cpu *c) {
    Resource *r = com_host(ARG(0)); uint32_t f = ARG(1), l = ARG(2);
    if (!r || f >= 6 || l >= (uint32_t)r->levels) RET(D3DERR_INVALIDCALL);
    lock_rect_out(ARG(3), r->mem + r->level_off[f][l], r->level_pitch[l], r->format, ARG(4));
    RET(S_OK);
}
static void cube_UnlockRect(Cpu *c) { Resource *r = com_host(ARG(0)); if (r) r->dirty = 1; RET(S_OK); }

// IDirect3DVertexBuffer8 / IDirect3DIndexBuffer8
static void buf_Lock(Cpu *c) {
    Resource *r = com_host(ARG(0));
    if (!r) RET(D3DERR_INVALIDCALL);
    ST32(ARG(3), r->mem + ARG(1));
    RET(S_OK);
}
static void buf_Unlock(Cpu *c) { Resource *r = com_host(ARG(0)); if (r) r->dirty = 1; RET(S_OK); }
static void vb_GetDesc(Cpu *c) {
    Resource *r = com_host(ARG(0)); uint32_t p = ARG(1);
    ST32(p, FMT_VERTEXDATA); ST32(p + 4, RT_VERTEXBUFFER); ST32(p + 8, r->usage); ST32(p + 12, r->pool); ST32(p + 16, r->size); ST32(p + 20, r->fvf);
    RET(S_OK);
}
static void ib_GetDesc(Cpu *c) {
    Resource *r = com_host(ARG(0)); uint32_t p = ARG(1);
    ST32(p, r->format); ST32(p + 4, RT_INDEXBUFFER); ST32(p + 8, r->usage); ST32(p + 12, r->pool); ST32(p + 16, r->size);
    RET(S_OK);
}

// IDirect3DSurface8
static void surf_AddRef(Cpu *c) {
    Surface *s = com_host(ARG(0));
    if (!s) RET(0);
    if (s->parent) s->parent->refs++;
    RET((uint32_t)++s->refs);
}
static void surf_Release(Cpu *c) {
    Surface *s = com_host(ARG(0));
    if (!s) RET(0);
    int n = --s->refs;
    if (s->parent) {
        if (--s->parent->refs == 0) res_destroy(s->parent);
    } else if (n == 0 && s != g_dev->backbuffer && s != g_dev->autodepth) {
        gl_interp_forget(s); if (s->own) gl_interp_forget(s->own);
        if (s->own) { gl_release_resource(s->own); if (s->own->mem) guest_free(s->own->mem); free(s->own); }
        if (g_dev->rt == s) g_dev->rt = g_dev->backbuffer;
        if (g_dev->ds == s) g_dev->ds = NULL;
        com_free(s->guest);
        free(s);
    }
    RET((uint32_t)(n < 0 ? 0 : n));
}
static void surf_GetContainer(Cpu *c) {
    Surface *s = com_host(ARG(0));
    if (!s || !s->parent) { ST32(ARG(2), 0); RET(E_NOINTERFACE); }
    s->parent->refs++;
    ST32(ARG(2), s->parent->guest);
    RET(S_OK);
}
static void surf_GetDesc(Cpu *c) {
    Surface *s = com_host(ARG(0));
    uint32_t pitch, size; level_layout(s->format, s->width, s->height, &pitch, &size);
    fill_surface_desc(ARG(1), s->format, RT_SURFACE, s->usage, s->parent ? s->parent->pool : 0, size, s->width, s->height);
    RET(S_OK);
}
static void surf_LockRect(Cpu *c) {
    Surface *s = com_host(ARG(0));
    uint32_t pitch, m = surface_mem(s, &pitch);
    if (!m) { fprintf(stderr, "[d3d] LockRect on a surface without memory (render target?)\n"); RET(D3DERR_INVALIDCALL); }
    lock_rect_out(ARG(1), m, pitch, s->format, ARG(2));
    RET(S_OK);
}
static void surf_UnlockRect(Cpu *c) {
    Surface *s = com_host(ARG(0));
    if (s->parent) s->parent->dirty = 1; else if (s->own) s->own->dirty = 1;
    RET(S_OK);
}

static Surface *standalone_surface(int w, int h, uint32_t fmt, uint32_t usage, int with_mem) {
    Surface *s = calloc(1, sizeof *s);
    s->refs = 1; s->width = w; s->height = h; s->format = fmt; s->usage = usage;
    s->own = calloc(1, sizeof(Resource));
    s->own->type = RT_SURFACE; s->own->width = w; s->own->height = h; s->own->levels = 1; s->own->faces = 1;
    s->own->format = fmt; s->own->usage = usage;
    uint32_t pitch, size; level_layout(fmt, w, h, &pitch, &size);
    s->own->level_pitch[0] = pitch; s->own->size = size;
    if (with_mem) { s->own->mem = guest_alloc(size); memset(G + s->own->mem, 0, size); }
    s->guest = com_new(&cls_surface, s);
    return s;
}

#define M(n, a, f) {#n, a, f}
#define RESOURCE_METHODS \
    M(QueryInterface, 3, com_QueryInterface), M(AddRef, 1, res_AddRef), M(Release, 1, res_Release), \
    M(GetDevice, 2, res_GetDevice), M(SetPrivateData, 5, res_SetPrivateData), M(GetPrivateData, 4, res_GetPrivateData), \
    M(FreePrivateData, 2, ret_ok), M(SetPriority, 2, res_SetPriority), M(GetPriority, 1, res_GetPriority), \
    M(PreLoad, 1, res_PreLoad), M(GetType, 1, res_GetType)
static const ComMethod texture_m[] = {
    RESOURCE_METHODS, M(SetLOD, 2, res_GetLOD), M(GetLOD, 1, res_GetLOD), M(GetLevelCount, 1, res_GetLevelCount),
    M(GetLevelDesc, 3, tex_GetLevelDesc), M(GetSurfaceLevel, 3, tex_GetSurfaceLevel), M(LockRect, 5, tex_LockRect),
    M(UnlockRect, 2, tex_UnlockRect), M(AddDirtyRect, 2, tex_AddDirtyRect)};
static const ComMethod cubetexture_m[] = {
    RESOURCE_METHODS, M(SetLOD, 2, res_GetLOD), M(GetLOD, 1, res_GetLOD), M(GetLevelCount, 1, res_GetLevelCount),
    M(GetLevelDesc, 3, tex_GetLevelDesc), M(GetCubeMapSurface, 4, cube_GetCubeMapSurface), M(LockRect, 6, cube_LockRect),
    M(UnlockRect, 3, cube_UnlockRect), M(AddDirtyRect, 3, cube_UnlockRect)};
static const ComMethod vb_m[] = {RESOURCE_METHODS, M(Lock, 5, buf_Lock), M(Unlock, 1, buf_Unlock), M(GetDesc, 2, vb_GetDesc)};
static const ComMethod ib_m[] = {RESOURCE_METHODS, M(Lock, 5, buf_Lock), M(Unlock, 1, buf_Unlock), M(GetDesc, 2, ib_GetDesc)};
static const ComMethod surface_m[] = {
    M(QueryInterface, 3, com_QueryInterface), M(AddRef, 1, surf_AddRef), M(Release, 1, surf_Release),
    M(GetDevice, 2, res_GetDevice), M(SetPrivateData, 5, res_SetPrivateData), M(GetPrivateData, 4, res_GetPrivateData),
    M(FreePrivateData, 2, ret_ok), M(GetContainer, 3, surf_GetContainer), M(GetDesc, 2, surf_GetDesc),
    M(LockRect, 4, surf_LockRect), M(UnlockRect, 1, surf_UnlockRect)};
#define CLS(n, arr) {n, sizeof arr / sizeof *arr, arr, 0}
static ComClass cls_texture = CLS("D3D8!IDirect3DTexture8", texture_m);
static ComClass cls_cubetexture = CLS("D3D8!IDirect3DCubeTexture8", cubetexture_m);
static ComClass cls_vb = CLS("D3D8!IDirect3DVertexBuffer8", vb_m);
static ComClass cls_ib = CLS("D3D8!IDirect3DIndexBuffer8", ib_m);
static ComClass cls_surface = CLS("D3D8!IDirect3DSurface8", surface_m);

// ---- caps & adapter ------------------------------------------------------------------------
static void fill_caps(uint32_t p) {
    memset(G + p, 0, 0xD4);
    ST32(p + 0x00, 1);                 // D3DDEVTYPE_HAL
    ST32(p + 0x0C, 0x20000u | 0x80000u | 0x20000000u);
    ST32(p + 0x10, 0x20);
    ST32(p + 0x14, 0x80000001u);
    ST32(p + 0x1C, 0x0009BFF0u);       // DevCaps incl. HWTRANSFORMANDLIGHT
    ST32(p + 0x20, 0x8F2);             // PrimitiveMiscCaps
    ST32(p + 0x24, 0x00736191u);       // RasterCaps
    ST32(p + 0x28, 0xFF); ST32(p + 0x2C, 0x1FFF); ST32(p + 0x30, 0x1FFF); ST32(p + 0x34, 0xFF);
    ST32(p + 0x38, 0x84208);           // ShadeCaps
    ST32(p + 0x3C, 0x14C45);           // TextureCaps
    ST32(p + 0x40, 0x07030700u); ST32(p + 0x44, 0x07030700u); ST32(p + 0x48, 0x03030300u);
    ST32(p + 0x4C, 0x3F); ST32(p + 0x50, 0x3F);
    ST32(p + 0x54, 0x1F);
    ST32(p + 0x58, 4096); ST32(p + 0x5C, 4096); ST32(p + 0x60, 256); ST32(p + 0x64, 8192); ST32(p + 0x68, 4096); ST32(p + 0x6C, 16);
    ST32(p + 0x70, u32f(1e10f));
    ST32(p + 0x88, 0xFF); ST32(p + 0x8C, 0x8);
    ST32(p + 0x90, 0x03FFFFFFu); ST32(p + 0x94, 8); ST32(p + 0x98, 4);
    ST32(p + 0x9C, 0x3B); ST32(p + 0xA0, 8); ST32(p + 0xA4, 0); ST32(p + 0xA8, 4); ST32(p + 0xAC, 0);
    ST32(p + 0xB0, u32f(64.0f)); ST32(p + 0xB4, 0xFFFFF); ST32(p + 0xB8, 0xFFFFF); ST32(p + 0xBC, 16); ST32(p + 0xC0, 255);
    ST32(p + 0xC4, 0); ST32(p + 0xC8, 0); ST32(p + 0xCC, 0); ST32(p + 0xD0, u32f(1.0f));
}

static const int modes[][2] = {{640, 480}, {800, 600}, {1024, 768}, {1280, 720}, {1280, 960}, {1600, 900}, {1920, 1080}};
enum { NMODES = sizeof modes / sizeof *modes };

static void d3d_AddRef(Cpu *c) { RET(2); }
static void d3d_Release(Cpu *c) { RET(1); }
static void d3d_GetAdapterCount(Cpu *c) { RET(1); }
static void d3d_GetAdapterIdentifier(Cpu *c) {
    uint32_t p = ARG(3);
    memset(G + p, 0, 1068);
    snprintf(GSTR(p), 512, "gles3.dll");
    snprintf(GSTR(p + 512), 512, "Adreno (D3D8 on OpenGL ES 3)");
    ST32(p + 1024, 0x0001); ST32(p + 1028, 0x0006000E);
    ST32(p + 1032, 0x5143); ST32(p + 1036, 0x0740);
    RET(S_OK);
}
static void d3d_GetAdapterModeCount(Cpu *c) { RET(NMODES * 2); }
static void d3d_EnumAdapterModes(Cpu *c) {
    uint32_t i = ARG(2), p = ARG(3);
    if (i >= NMODES * 2) RET(D3DERR_INVALIDCALL);
    ST32(p, (uint32_t)modes[i % NMODES][0]); ST32(p + 4, (uint32_t)modes[i % NMODES][1]); ST32(p + 8, 60);
    ST32(p + 12, i < NMODES ? FMT_X8R8G8B8 : FMT_R5G6B5);
    RET(S_OK);
}
static void d3d_GetAdapterDisplayMode(Cpu *c) {
    uint32_t p = ARG(2);
    ST32(p, (uint32_t)screen_w); ST32(p + 4, (uint32_t)screen_h); ST32(p + 8, 60); ST32(p + 12, FMT_X8R8G8B8);
    RET(S_OK);
}
static void d3d_CheckDeviceFormat(Cpu *c) {   // (adapter, devtype, adapterfmt, usage, rtype, checkfmt)
    uint32_t usage = ARG(4), f = ARG(6);
    int ok;
    if (usage & USAGE_DEPTHSTENCIL) ok = f == FMT_D16 || f == FMT_D24S8 || f == FMT_D24X8 || f == FMT_D32;
    else if (usage & USAGE_RENDERTARGET) ok = f == FMT_A8R8G8B8 || f == FMT_X8R8G8B8 || f == FMT_R5G6B5;
    else ok = fmt_bytes(f) || fmt_is_block(f);
    if (f == FMT_P8 || f == FMT_R8G8B8) ok = 0;
    RET(ok ? S_OK : D3DERR_NOTAVAILABLE);
}
static void d3d_CheckDeviceMultiSampleType(Cpu *c) { RET(ARG(5) == 0 ? S_OK : D3DERR_NOTAVAILABLE); }
static void d3d_GetDeviceCaps(Cpu *c) { fill_caps(ARG(3)); RET(S_OK); }
static void d3d_GetAdapterMonitor(Cpu *c) { RET(0x00010001); }
static void d3d_CreateDevice(Cpu *c);

static const ComMethod d3d_m[] = {
    M(QueryInterface, 3, com_QueryInterface), M(AddRef, 1, d3d_AddRef), M(Release, 1, d3d_Release),
    M(RegisterSoftwareDevice, 2, ret_ok), M(GetAdapterCount, 1, d3d_GetAdapterCount),
    M(GetAdapterIdentifier, 4, d3d_GetAdapterIdentifier), M(GetAdapterModeCount, 2, d3d_GetAdapterModeCount),
    M(EnumAdapterModes, 4, d3d_EnumAdapterModes), M(GetAdapterDisplayMode, 3, d3d_GetAdapterDisplayMode),
    M(CheckDeviceType, 6, ret_ok), M(CheckDeviceFormat, 7, d3d_CheckDeviceFormat),
    M(CheckDeviceMultiSampleType, 6, d3d_CheckDeviceMultiSampleType), M(CheckDepthStencilMatch, 6, ret_ok),
    M(GetDeviceCaps, 4, d3d_GetDeviceCaps), M(GetAdapterMonitor, 2, d3d_GetAdapterMonitor), M(CreateDevice, 7, d3d_CreateDevice)};
static ComClass cls_d3d = CLS("D3D8!IDirect3D8", d3d_m);

static uint32_t d3d_obj;
static void imp_Direct3DCreate8(Cpu *c) {
    if (!d3d_obj) d3d_obj = com_new(&cls_d3d, NULL);
    fprintf(stderr, "[d3d] Direct3DCreate8(%u) -> %08x\n", ARG(0), d3d_obj);
    RET(d3d_obj);
}

// ---- device -----------------------------------------------------------------------------------
static ComClass cls_device;

static void identity(float *m) { memset(m, 0, 64); m[0] = m[5] = m[10] = m[15] = 1; }

static void device_defaults(Device *d) {
    memset(d->rs, 0, sizeof d->rs);
    uint32_t *rs = d->rs;
    rs[7] = d->auto_depth; rs[8] = 3; rs[9] = 2; rs[14] = 1; rs[19] = 2; rs[20] = 1; rs[22] = 3; rs[23] = 4; rs[25] = 8;
    rs[37] = u32f(1); rs[38] = u32f(1); rs[56] = 8; rs[53] = rs[54] = rs[55] = 1; rs[58] = rs[59] = 0xFFFFFFFFu;
    rs[60] = 0xFFFFFFFFu; rs[136] = 1; rs[137] = 1; rs[141] = 1; rs[142] = 1; rs[145] = 1; rs[146] = 2;
    rs[154] = u32f(1); rs[155] = u32f(1); rs[158] = u32f(1); rs[162] = 0xFFFFFFFFu; rs[166] = u32f(64); rs[168] = 0xF; rs[171] = 1;
    for (int s = 0; s < 8; s++) {
        uint32_t *t = d->tss[s];
        memset(t, 0, 32 * 4);
        t[1] = s == 0 ? 4 : 1; t[2] = 2; t[3] = 1; t[4] = s == 0 ? 2 : 1; t[5] = 2; t[6] = 1;
        t[11] = (uint32_t)s; t[13] = t[14] = t[25] = 1; t[16] = t[17] = 1; t[18] = 0; t[21] = 1; t[26] = t[27] = t[28] = 1;
    }
    for (int i = 0; i < 512; i++) identity(d->transforms[i]);
    d->vp = (Viewport){0, 0, (uint32_t)d->bb_w, (uint32_t)d->bb_h, 0, 1};
}

static void read_pp(Device *d, uint32_t pp) {
    d->bb_w = (int)LD32(pp); d->bb_h = (int)LD32(pp + 4); d->bb_fmt = LD32(pp + 8);
    d->auto_depth = (int)LD32(pp + 32); d->ds_fmt = LD32(pp + 36);
    if (LD32(pp + 24)) d->hwnd = LD32(pp + 24);
    if (!d->bb_w) d->bb_w = 640;
    if (!d->bb_h) d->bb_h = 480;
    if (!d->bb_fmt) d->bb_fmt = FMT_X8R8G8B8;
    ST32(pp, (uint32_t)d->bb_w); ST32(pp + 4, (uint32_t)d->bb_h); ST32(pp + 8, d->bb_fmt);
    if (!LD32(pp + 12)) ST32(pp + 12, 1);
    fprintf(stderr, "[d3d] present params: %dx%d fmt %u count %u swap %u windowed %u depth %d fmt %u flags %x interval %x\n",
            d->bb_w, d->bb_h, d->bb_fmt, LD32(pp + 12), LD32(pp + 20), LD32(pp + 28), d->auto_depth, d->ds_fmt, LD32(pp + 40), LD32(pp + 48));
}

static void make_backbuffer(Device *d) {
    d->backbuffer = standalone_surface(d->bb_w, d->bb_h, d->bb_fmt, USAGE_RENDERTARGET, 0);
    d->backbuffer->refs = 1 << 20;
    d->autodepth = d->auto_depth ? standalone_surface(d->bb_w, d->bb_h, d->ds_fmt, USAGE_DEPTHSTENCIL, 0) : NULL;
    if (d->autodepth) d->autodepth->refs = 1 << 20;
    d->rt = d->backbuffer; d->ds = d->autodepth;
}

static void d3d_CreateDevice(Cpu *c) {   // (adapter, devtype, hFocusWindow, flags, pp, ppDevice)
    Device *d = calloc(1, sizeof *d);
    d->refs = 1; d->d3d = ARG(0); d->hwnd = ARG(3);
    read_pp(d, ARG(5));
    fprintf(stderr, "[d3d] CreateDevice type %u hwnd %08x flags %x\n", ARG(2), ARG(3), ARG(4));
    make_backbuffer(d);
    device_defaults(d);
    d->guest = com_new(&cls_device, d);
    g_dev = d;
    if (gl_init(d)) { ST32(ARG(6), 0); RET(D3DERR_NOTAVAILABLE); }
    ST32(ARG(6), d->guest);
    RET(S_OK);
}

#define DEV Device *d = com_host(ARG(0)); (void)d
static void dev_AddRef(Cpu *c) { DEV; RET((uint32_t)++d->refs); }
static void dev_Release(Cpu *c) { DEV; RET((uint32_t)(--d->refs > 0 ? d->refs : 0)); }
static void dev_GetAvailableTextureMem(Cpu *c) { RET(256u << 20); }
static void dev_GetDirect3D(Cpu *c) { DEV; ST32(ARG(1), d->d3d); RET(S_OK); }
static void dev_GetDeviceCaps(Cpu *c) { fill_caps(ARG(1)); RET(S_OK); }
static void dev_GetDisplayMode(Cpu *c) {
    uint32_t p = ARG(1);
    ST32(p, (uint32_t)screen_w); ST32(p + 4, (uint32_t)screen_h); ST32(p + 8, 60); ST32(p + 12, FMT_X8R8G8B8);
    RET(S_OK);
}
static void dev_GetCreationParameters(Cpu *c) { DEV; uint32_t p = ARG(1); ST32(p, 0); ST32(p + 4, 1); ST32(p + 8, d->hwnd); ST32(p + 12, 0x40); RET(S_OK); }
static int cursor_shown;
static void dev_ShowCursor(Cpu *c) { int prev = cursor_shown; cursor_shown = ARG(1) != 0; RET((uint32_t)prev); }
void gl_interp_reset(void);
static void dev_Reset(Cpu *c) {
    DEV;
    gl_interp_reset();
    read_pp(d, ARG(1));
    gl_release_resource(d->backbuffer->own);
    if (d->autodepth) gl_release_resource(d->autodepth->own);
    free(d->backbuffer); free(d->autodepth);
    make_backbuffer(d);
    device_defaults(d);
    RET(gl_init(d) ? D3DERR_NOTAVAILABLE : S_OK);
}
void input_frame(void);
// Frame pacing: the game's limiter (0x82C43C) waits for a QPC period (10 MHz ticks) stored at
// 0xACBE50 (set to n/60 s by 0x82C40C; n = 2 -> 30 fps). PSO_FPS overrides it (0 = unlocked).
static void pace(void) {
    static int fps = -2;
    if (fps == -2) { const char *e = getenv("PSO_FPS"); fps = e ? atoi(e) : -1; if (fps >= 0) fprintf(stderr, "[d3d] frame rate override %d\n", fps); }
    if (fps < 0) return;
    uint64_t period = fps ? 10000000u / (unsigned)fps : 0;
    ST32(0xACBE50, (uint32_t)period); ST32(0xACBE54, (uint32_t)(period >> 32));
}
static void dev_Present(Cpu *c) { DEV; gl_present(d); d->frame++; input_frame(); pace(); RET(S_OK); }
static void dev_GetBackBuffer(Cpu *c) { DEV; ST32(ARG(3), d->backbuffer->guest); RET(S_OK); }
static void dev_GetRasterStatus(Cpu *c) { ST32(ARG(1), 0); ST32(ARG(1) + 4, 0); RET(S_OK); }
static void dev_SetGammaRamp(Cpu *c) {}
static void dev_GetGammaRamp(Cpu *c) {
    for (uint32_t ch = 0; ch < 3; ch++) for (uint32_t i = 0; i < 256; i++) ST16(ARG(1) + ch * 512 + i * 2, (uint16_t)(i * 257));
}

static void dev_CreateTexture(Cpu *c) {   // (w, h, levels, usage, fmt, pool, pp)
    Resource *r = texture_new(&cls_texture, RT_TEXTURE, (int)ARG(1), (int)ARG(2), (int)ARG(3), 1, ARG(4), ARG(5), ARG(6));
    if (d3d_trace) fprintf(stderr, "[d3d] CreateTexture %ux%u levels %d usage %x fmt %x pool %u -> %08x\n", ARG(1), ARG(2), r->levels, ARG(4), ARG(5), ARG(6), r->guest);
    ST32(ARG(7), r->guest);
    RET(S_OK);
}
static void dev_CreateCubeTexture(Cpu *c) {   // (edge, levels, usage, fmt, pool, pp)
    Resource *r = texture_new(&cls_cubetexture, RT_CUBETEXTURE, (int)ARG(1), (int)ARG(1), (int)ARG(2), 6, ARG(3), ARG(4), ARG(5));
    ST32(ARG(6), r->guest);
    RET(S_OK);
}
static void dev_CreateVertexBuffer(Cpu *c) {   // (len, usage, fvf, pool, pp)
    Resource *r = res_new(RT_VERTEXBUFFER, &cls_vb);
    r->size = ARG(1); r->usage = ARG(2); r->fvf = ARG(3); r->pool = ARG(4); r->format = FMT_VERTEXDATA;
    r->mem = guest_alloc(r->size ? r->size : 4);
    r->dirty = 1;
    ST32(ARG(5), r->guest);
    RET(S_OK);
}
static void dev_CreateIndexBuffer(Cpu *c) {   // (len, usage, fmt, pool, pp)
    Resource *r = res_new(RT_INDEXBUFFER, &cls_ib);
    r->size = ARG(1); r->usage = ARG(2); r->format = ARG(3); r->pool = ARG(4);
    r->mem = guest_alloc(r->size ? r->size : 4);
    r->dirty = 1;
    ST32(ARG(5), r->guest);
    RET(S_OK);
}
static void dev_CreateRenderTarget(Cpu *c) {   // (w, h, fmt, ms, lockable, pp)
    Surface *s = standalone_surface((int)ARG(1), (int)ARG(2), ARG(3), USAGE_RENDERTARGET, 0);
    ST32(ARG(6), s->guest);
    RET(S_OK);
}
static void dev_CreateDepthStencilSurface(Cpu *c) {   // (w, h, fmt, ms, pp)
    Surface *s = standalone_surface((int)ARG(1), (int)ARG(2), ARG(3), USAGE_DEPTHSTENCIL, 0);
    ST32(ARG(5), s->guest);
    RET(S_OK);
}
static void dev_CreateImageSurface(Cpu *c) {   // (w, h, fmt, pp)
    Surface *s = standalone_surface((int)ARG(1), (int)ARG(2), ARG(3), 0, 1);
    ST32(ARG(4), s->guest);
    RET(S_OK);
}
static void dev_CopyRects(Cpu *c) {   // (src, rects, n, dst, points)
    DEV;
    Surface *src = com_host(ARG(1)), *dst = com_host(ARG(4));
    if (!src || !dst) RET(D3DERR_INVALIDCALL);
    uint32_t n = ARG(3) ? ARG(3) : 1;
    for (uint32_t i = 0; i < n; i++) {
        int r[4] = {0, 0, src->width, src->height}, dx = 0, dy = 0;
        if (ARG(2)) for (int k = 0; k < 4; k++) r[k] = (int)LD32(ARG(2) + 16 * i + 4 * (uint32_t)k);
        if (ARG(5)) { dx = (int)LD32(ARG(5) + 8 * i); dy = (int)LD32(ARG(5) + 8 * i + 4); }
        else { dx = r[0]; dy = r[1]; }
        uint32_t sp, dp, sm = surface_mem(src, &sp), dm = surface_mem(dst, &dp);
        if (sm && dm && !fmt_is_block(src->format)) {
            int b = fmt_bytes(src->format);
            for (int y = r[1]; y < r[3]; y++)
                memmove(G + dm + (uint32_t)(dy + y - r[1]) * dp + (uint32_t)(dx * b), G + sm + (uint32_t)y * sp + (uint32_t)(r[0] * b), (size_t)((r[2] - r[0]) * b));
            if (dst->parent) dst->parent->dirty = 1; else dst->own->dirty = 1;
        } else if (sm && dm) {
            uint32_t bs = src->format == FMT_DXT1 ? 8 : 16;
            for (int y = r[1] / 4; y < (r[3] + 3) / 4; y++)
                memmove(G + dm + (uint32_t)(dy / 4 + y - r[1] / 4) * dp + (uint32_t)(dx / 4) * bs, G + sm + (uint32_t)y * sp + (uint32_t)(r[0] / 4) * bs, (size_t)((r[2] - r[0] + 3) / 4) * bs);
            if (dst->parent) dst->parent->dirty = 1; else dst->own->dirty = 1;
        } else gl_copy_surface(d, src, r, dst, dx, dy);
    }
    RET(S_OK);
}
static void dev_UpdateTexture(Cpu *c) {
    Resource *s = com_host(ARG(1)), *t = com_host(ARG(2));
    if (!s || !t) RET(D3DERR_INVALIDCALL);
    memcpy(G + t->mem, G + s->mem, s->size < t->size ? s->size : t->size);
    t->dirty = 1;
    RET(S_OK);
}
static void dev_SetRenderTarget(Cpu *c) {   // (rt, zs)
    DEV;
    if (ARG(1)) d->rt = com_host(ARG(1));
    d->ds = ARG(2) ? com_host(ARG(2)) : NULL;
    RET(S_OK);
}
static void dev_GetRenderTarget(Cpu *c) {
    DEV;
    if (d->rt->parent) d->rt->parent->refs++;
    d->rt->refs++;
    ST32(ARG(1), d->rt->guest);
    RET(S_OK);
}
static void dev_GetDepthStencilSurface(Cpu *c) {
    DEV;
    if (!d->ds) { ST32(ARG(1), 0); RET(0x88760866u); }
    d->ds->refs++;
    ST32(ARG(1), d->ds->guest);
    RET(S_OK);
}
static void dev_BeginScene(Cpu *c) { DEV; d->in_scene = 1; RET(S_OK); }
static void dev_EndScene(Cpu *c) { DEV; d->in_scene = 0; RET(S_OK); }
static void dev_Clear(Cpu *c) { DEV; gl_clear(d, ARG(1), ARG(2), ARG(3), ARG(4), f32a(ARG(5)), ARG(6)); RET(S_OK); }
static void dev_SetTransform(Cpu *c) { DEV; uint32_t t = ARG(1); if (t < 512) memcpy(d->transforms[t], G + ARG(2), 64); RET(S_OK); }
static void dev_GetTransform(Cpu *c) { DEV; uint32_t t = ARG(1); if (t < 512) memcpy(G + ARG(2), d->transforms[t], 64); RET(S_OK); }
static void dev_MultiplyTransform(Cpu *c) {
    DEV; uint32_t t = ARG(1);
    if (t >= 512) RET(S_OK);
    float a[16], b[16], r[16];
    memcpy(a, d->transforms[t], 64); memcpy(b, G + ARG(2), 64);
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) { float s = 0; for (int k = 0; k < 4; k++) s += a[i * 4 + k] * b[k * 4 + j]; r[i * 4 + j] = s; }
    memcpy(d->transforms[t], r, 64);
    RET(S_OK);
}
static void dev_SetViewport(Cpu *c) { DEV; memcpy(&d->vp, G + ARG(1), sizeof d->vp); RET(S_OK); }
static void dev_GetViewport(Cpu *c) { DEV; memcpy(G + ARG(1), &d->vp, sizeof d->vp); RET(S_OK); }
static void dev_SetMaterial(Cpu *c) { DEV; memcpy(&d->mat, G + ARG(1), 68); RET(S_OK); }
static void dev_GetMaterial(Cpu *c) { DEV; memcpy(G + ARG(1), &d->mat, 68); RET(S_OK); }
static void dev_SetLight(Cpu *c) { DEV; if (ARG(1) < 16) memcpy(&d->lights[ARG(1)], G + ARG(2), 104); RET(S_OK); }
static void dev_GetLight(Cpu *c) { DEV; if (ARG(1) < 16) memcpy(G + ARG(2), &d->lights[ARG(1)], 104); RET(S_OK); }
static void dev_LightEnable(Cpu *c) { DEV; if (ARG(1) < 16) d->light_on[ARG(1)] = ARG(2) != 0; RET(S_OK); }
static void dev_GetLightEnable(Cpu *c) { DEV; ST32(ARG(2), ARG(1) < 16 ? (uint32_t)d->light_on[ARG(1)] : 0); RET(S_OK); }
static void dev_SetClipPlane(Cpu *c) { DEV; if (ARG(1) < 6) memcpy(d->clip[ARG(1)], G + ARG(2), 16); RET(S_OK); }
static void dev_GetClipPlane(Cpu *c) { DEV; if (ARG(1) < 6) memcpy(G + ARG(2), d->clip[ARG(1)], 16); RET(S_OK); }
static void dev_SetRenderState(Cpu *c) { DEV; if (ARG(1) < 256) d->rs[ARG(1)] = ARG(2); RET(S_OK); }
static void dev_GetRenderState(Cpu *c) { DEV; ST32(ARG(2), ARG(1) < 256 ? d->rs[ARG(1)] : 0); RET(S_OK); }
static void dev_GetTexture(Cpu *c) {
    DEV; Resource *r = ARG(1) < 8 ? d->tex[ARG(1)] : NULL;
    if (r) r->refs++;
    ST32(ARG(2), r ? r->guest : 0);
    RET(S_OK);
}
static void dev_SetTexture(Cpu *c) { DEV; if (ARG(1) < 8) d->tex[ARG(1)] = ARG(2) ? com_host(ARG(2)) : NULL; RET(S_OK); }
static void dev_GetTextureStageState(Cpu *c) { DEV; ST32(ARG(3), ARG(1) < 8 && ARG(2) < 32 ? d->tss[ARG(1)][ARG(2)] : 0); RET(S_OK); }
static void dev_SetTextureStageState(Cpu *c) { DEV; if (ARG(1) < 8 && ARG(2) < 32) d->tss[ARG(1)][ARG(2)] = ARG(3); RET(S_OK); }
static void dev_ValidateDevice(Cpu *c) { if (ARG(1)) ST32(ARG(1), 1); RET(S_OK); }
static void dev_GetInfo(Cpu *c) { RET(1); }   // S_FALSE
static void dev_SetPaletteEntries(Cpu *c) {
    DEV; uint32_t n = ARG(1);
    if (n < 256) { memcpy(d->palette[n], G + ARG(2), 1024); d->palette_ver[n]++; }
    RET(S_OK);
}
static void dev_GetPaletteEntries(Cpu *c) { DEV; if (ARG(1) < 256) memcpy(G + ARG(2), d->palette[ARG(1)], 1024); RET(S_OK); }
static void dev_SetCurrentTexturePalette(Cpu *c) { DEV; d->cur_palette = (int)(ARG(1) & 255); RET(S_OK); }
static void dev_GetCurrentTexturePalette(Cpu *c) { DEV; ST32(ARG(1), (uint32_t)d->cur_palette); RET(S_OK); }
Cpu *draw_cpu;   // the caller of the current draw (PSO_DRAW_TRACE)
static void dev_DrawPrimitive(Cpu *c) { DEV; draw_cpu = c; gl_draw(d, ARG(1), ARG(2), ARG(3)); RET(S_OK); }
static void dev_DrawIndexedPrimitive(Cpu *c) { DEV; draw_cpu = c; gl_draw_indexed(d, ARG(1), ARG(2), ARG(3), ARG(4), ARG(5)); RET(S_OK); }
static void dev_DrawPrimitiveUP(Cpu *c) { DEV; draw_cpu = c; gl_draw_up(d, ARG(1), ARG(2), ARG(3), ARG(4)); RET(S_OK); }
static void dev_DrawIndexedPrimitiveUP(Cpu *c) { DEV; draw_cpu = c; gl_draw_indexed_up(d, ARG(1), ARG(2), ARG(3), ARG(4), ARG(5), ARG(6), ARG(7), ARG(8)); RET(S_OK); }
static void dev_SetVertexShader(Cpu *c) { DEV; d->vshader = ARG(1); RET(S_OK); }
static void dev_GetVertexShader(Cpu *c) { DEV; ST32(ARG(1), d->vshader); RET(S_OK); }
static void dev_SetStreamSource(Cpu *c) {
    DEV;
    if (ARG(1) < 16) { d->stream[ARG(1)] = ARG(2) ? com_host(ARG(2)) : NULL; d->stream_stride[ARG(1)] = ARG(3); }
    RET(S_OK);
}
static void dev_GetStreamSource(Cpu *c) {
    DEV; Resource *r = ARG(1) < 16 ? d->stream[ARG(1)] : NULL;
    if (r) r->refs++;
    ST32(ARG(2), r ? r->guest : 0); ST32(ARG(3), ARG(1) < 16 ? d->stream_stride[ARG(1)] : 0);
    RET(S_OK);
}
static void dev_SetIndices(Cpu *c) { DEV; d->indices = ARG(1) ? com_host(ARG(1)) : NULL; d->base_vertex = ARG(2); RET(S_OK); }
static void dev_GetIndices(Cpu *c) {
    DEV;
    if (d->indices) d->indices->refs++;
    ST32(ARG(1), d->indices ? d->indices->guest : 0); ST32(ARG(2), d->base_vertex);
    RET(S_OK);
}
static void dev_SetPixelShader(Cpu *c) { DEV; d->pshader = ARG(1); RET(S_OK); }
static void dev_GetPixelShader(Cpu *c) { DEV; ST32(ARG(1), d->pshader); RET(S_OK); }

// State blocks: snapshots of the whole device state (recorded blocks capture everything too).
typedef struct {
    uint32_t rs[256], tss[8][32], vshader, base_vertex, stream_stride[16];
    float transforms[24][16], world[4][16];
    Viewport vp; Material mat; Light lights[16]; int light_on[16];
    Resource *tex[8], *stream[16], *indices;
} StateBlock;
static StateBlock *blocks[4096];
static int nblocks = 1, recording;
static void sb_capture(Device *d, StateBlock *b) {
    memcpy(b->rs, d->rs, sizeof b->rs); memcpy(b->tss, d->tss, sizeof b->tss);
    memcpy(b->transforms, d->transforms, sizeof b->transforms); memcpy(b->world, d->transforms[256], sizeof b->world);
    b->vp = d->vp; b->mat = d->mat; memcpy(b->lights, d->lights, sizeof b->lights); memcpy(b->light_on, d->light_on, sizeof b->light_on);
    memcpy(b->tex, d->tex, sizeof b->tex); memcpy(b->stream, d->stream, sizeof b->stream); memcpy(b->stream_stride, d->stream_stride, sizeof b->stream_stride);
    b->indices = d->indices; b->vshader = d->vshader; b->base_vertex = d->base_vertex;
}
static void sb_apply(Device *d, StateBlock *b) {
    memcpy(d->rs, b->rs, sizeof b->rs); memcpy(d->tss, b->tss, sizeof b->tss);
    memcpy(d->transforms, b->transforms, sizeof b->transforms); memcpy(d->transforms[256], b->world, sizeof b->world);
    d->vp = b->vp; d->mat = b->mat; memcpy(d->lights, b->lights, sizeof b->lights); memcpy(d->light_on, b->light_on, sizeof b->light_on);
    memcpy(d->tex, b->tex, sizeof b->tex); memcpy(d->stream, b->stream, sizeof b->stream); memcpy(d->stream_stride, b->stream_stride, sizeof b->stream_stride);
    d->indices = b->indices; d->vshader = b->vshader; d->base_vertex = b->base_vertex;
}
static uint32_t sb_new(Device *d) {
    if (nblocks >= 4096) return 0;
    StateBlock *b = calloc(1, sizeof *b);
    sb_capture(d, b);
    blocks[nblocks] = b;
    return (uint32_t)nblocks++;
}
static void dev_BeginStateBlock(Cpu *c) { recording = 1; RET(S_OK); }
static void dev_EndStateBlock(Cpu *c) { DEV; recording = 0; ST32(ARG(1), sb_new(d)); RET(S_OK); }
static void dev_CreateStateBlock(Cpu *c) { DEV; ST32(ARG(2), sb_new(d)); RET(S_OK); }
static void dev_ApplyStateBlock(Cpu *c) { DEV; if (ARG(1) < 4096 && blocks[ARG(1)]) sb_apply(d, blocks[ARG(1)]); RET(S_OK); }
static void dev_CaptureStateBlock(Cpu *c) { DEV; if (ARG(1) < 4096 && blocks[ARG(1)]) sb_capture(d, blocks[ARG(1)]); RET(S_OK); }
static void dev_DeleteStateBlock(Cpu *c) { if (ARG(1) < 4096) { free(blocks[ARG(1)]); blocks[ARG(1)] = NULL; } RET(S_OK); }

static const ComMethod device_m[] = {
    M(QueryInterface, 3, com_QueryInterface), M(AddRef, 1, dev_AddRef), M(Release, 1, dev_Release),
    M(TestCooperativeLevel, 1, ret_ok), M(GetAvailableTextureMem, 1, dev_GetAvailableTextureMem),
    M(ResourceManagerDiscardBytes, 2, ret_ok), M(GetDirect3D, 2, dev_GetDirect3D), M(GetDeviceCaps, 2, dev_GetDeviceCaps),
    M(GetDisplayMode, 2, dev_GetDisplayMode), M(GetCreationParameters, 2, dev_GetCreationParameters),
    M(SetCursorProperties, 4, ret_ok), M(SetCursorPosition, 4, dev_SetGammaRamp), M(ShowCursor, 2, dev_ShowCursor),
    M(CreateAdditionalSwapChain, 3, NULL), M(Reset, 2, dev_Reset), M(Present, 5, dev_Present),
    M(GetBackBuffer, 4, dev_GetBackBuffer), M(GetRasterStatus, 2, dev_GetRasterStatus),
    M(SetGammaRamp, 3, dev_SetGammaRamp), M(GetGammaRamp, 2, dev_GetGammaRamp),
    M(CreateTexture, 8, dev_CreateTexture), M(CreateVolumeTexture, 9, NULL), M(CreateCubeTexture, 7, dev_CreateCubeTexture),
    M(CreateVertexBuffer, 6, dev_CreateVertexBuffer), M(CreateIndexBuffer, 6, dev_CreateIndexBuffer),
    M(CreateRenderTarget, 7, dev_CreateRenderTarget), M(CreateDepthStencilSurface, 6, dev_CreateDepthStencilSurface),
    M(CreateImageSurface, 5, dev_CreateImageSurface), M(CopyRects, 6, dev_CopyRects), M(UpdateTexture, 3, dev_UpdateTexture),
    M(GetFrontBuffer, 2, NULL), M(SetRenderTarget, 3, dev_SetRenderTarget), M(GetRenderTarget, 2, dev_GetRenderTarget),
    M(GetDepthStencilSurface, 2, dev_GetDepthStencilSurface), M(BeginScene, 1, dev_BeginScene), M(EndScene, 1, dev_EndScene),
    M(Clear, 7, dev_Clear), M(SetTransform, 3, dev_SetTransform), M(GetTransform, 3, dev_GetTransform),
    M(MultiplyTransform, 3, dev_MultiplyTransform), M(SetViewport, 2, dev_SetViewport), M(GetViewport, 2, dev_GetViewport),
    M(SetMaterial, 2, dev_SetMaterial), M(GetMaterial, 2, dev_GetMaterial), M(SetLight, 3, dev_SetLight), M(GetLight, 3, dev_GetLight),
    M(LightEnable, 3, dev_LightEnable), M(GetLightEnable, 3, dev_GetLightEnable), M(SetClipPlane, 3, dev_SetClipPlane),
    M(GetClipPlane, 3, dev_GetClipPlane), M(SetRenderState, 3, dev_SetRenderState), M(GetRenderState, 3, dev_GetRenderState),
    M(BeginStateBlock, 1, dev_BeginStateBlock), M(EndStateBlock, 2, dev_EndStateBlock), M(ApplyStateBlock, 2, dev_ApplyStateBlock),
    M(CaptureStateBlock, 2, dev_CaptureStateBlock), M(DeleteStateBlock, 2, dev_DeleteStateBlock),
    M(CreateStateBlock, 3, dev_CreateStateBlock), M(SetClipStatus, 2, ret_ok), M(GetClipStatus, 2, ret_ok),
    M(GetTexture, 3, dev_GetTexture), M(SetTexture, 3, dev_SetTexture), M(GetTextureStageState, 4, dev_GetTextureStageState),
    M(SetTextureStageState, 4, dev_SetTextureStageState), M(ValidateDevice, 2, dev_ValidateDevice), M(GetInfo, 4, dev_GetInfo),
    M(SetPaletteEntries, 3, dev_SetPaletteEntries), M(GetPaletteEntries, 3, dev_GetPaletteEntries),
    M(SetCurrentTexturePalette, 2, dev_SetCurrentTexturePalette), M(GetCurrentTexturePalette, 2, dev_GetCurrentTexturePalette),
    M(DrawPrimitive, 4, dev_DrawPrimitive), M(DrawIndexedPrimitive, 6, dev_DrawIndexedPrimitive),
    M(DrawPrimitiveUP, 5, dev_DrawPrimitiveUP), M(DrawIndexedPrimitiveUP, 9, dev_DrawIndexedPrimitiveUP),
    M(ProcessVertices, 6, NULL), M(CreateVertexShader, 5, NULL), M(SetVertexShader, 2, dev_SetVertexShader),
    M(GetVertexShader, 2, dev_GetVertexShader), M(DeleteVertexShader, 2, NULL), M(SetVertexShaderConstant, 4, NULL),
    M(GetVertexShaderConstant, 4, NULL), M(GetVertexShaderDeclaration, 4, NULL), M(GetVertexShaderFunction, 4, NULL),
    M(SetStreamSource, 4, dev_SetStreamSource), M(GetStreamSource, 4, dev_GetStreamSource), M(SetIndices, 3, dev_SetIndices),
    M(GetIndices, 3, dev_GetIndices), M(CreatePixelShader, 3, NULL), M(SetPixelShader, 2, dev_SetPixelShader),
    M(GetPixelShader, 2, dev_GetPixelShader), M(DeletePixelShader, 2, NULL), M(SetPixelShaderConstant, 4, NULL),
    M(GetPixelShaderConstant, 4, NULL), M(GetPixelShaderFunction, 3, NULL), M(DrawRectPatch, 4, NULL), M(DrawTriPatch, 4, NULL),
    M(DeletePatch, 2, NULL)};
static ComClass cls_device = CLS("D3D8!IDirect3DDevice8", device_m);

const ImportDef d3d8_imports[] = {
    {"D3D8.DLL!Direct3DCreate8", 1, imp_Direct3DCreate8},
    {0, 0, 0},
};

_Static_assert(sizeof d3d_m / sizeof *d3d_m == 16, "IDirect3D8 has 16 methods");
_Static_assert(sizeof device_m / sizeof *device_m == 97, "IDirect3DDevice8 has 97 methods");
_Static_assert(sizeof texture_m / sizeof *texture_m == 19, "IDirect3DTexture8 has 19 methods");
_Static_assert(sizeof cubetexture_m / sizeof *cubetexture_m == 19, "IDirect3DCubeTexture8 has 19 methods");
_Static_assert(sizeof vb_m / sizeof *vb_m == 14, "IDirect3DVertexBuffer8 has 14 methods");
_Static_assert(sizeof ib_m / sizeof *ib_m == 14, "IDirect3DIndexBuffer8 has 14 methods");
_Static_assert(sizeof surface_m / sizeof *surface_m == 11, "IDirect3DSurface8 has 11 methods");
