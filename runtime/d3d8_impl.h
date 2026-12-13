// Direct3D 8 on OpenGL ES 3: shared definitions between the COM front end (d3d8.c) and the
// GL back end (d3d8_gl.c).
#pragma once
#include "com.h"
#include <pthread.h>

// ---- D3D8 constants used here ------------------------------------------------------------------
enum {
    FMT_R8G8B8 = 20, FMT_A8R8G8B8 = 21, FMT_X8R8G8B8 = 22, FMT_R5G6B5 = 23, FMT_X1R5G5B5 = 24, FMT_A1R5G5B5 = 25,
    FMT_A4R4G4B4 = 26, FMT_A8 = 28, FMT_X4R4G4B4 = 30, FMT_P8 = 41, FMT_L8 = 50, FMT_A8L8 = 51,
    FMT_D16_LOCKABLE = 70, FMT_D32 = 71, FMT_D15S1 = 73, FMT_D24S8 = 75, FMT_D24X8 = 77, FMT_D24X4S4 = 79, FMT_D16 = 80,
    FMT_VERTEXDATA = 100, FMT_INDEX16 = 101, FMT_INDEX32 = 102,
    FMT_DXT1 = 0x31545844, FMT_DXT2 = 0x32545844, FMT_DXT3 = 0x33545844, FMT_DXT4 = 0x34545844, FMT_DXT5 = 0x35545844,
};
enum { RT_SURFACE = 1, RT_VOLUME, RT_TEXTURE, RT_VOLUMETEXTURE, RT_CUBETEXTURE, RT_VERTEXBUFFER, RT_INDEXBUFFER };
enum { USAGE_RENDERTARGET = 1, USAGE_DEPTHSTENCIL = 2 };

// FVF
enum { FVF_XYZ = 0x2, FVF_XYZRHW = 0x4, FVF_POSMASK = 0xE, FVF_NORMAL = 0x10, FVF_PSIZE = 0x20, FVF_DIFFUSE = 0x40,
       FVF_SPECULAR = 0x80, FVF_LASTBETA_UBYTE4 = 0x1000 };

// ---- objects ----------------------------------------------------------------------------------
typedef struct Resource Resource;
typedef struct Surface Surface;

struct Resource {
    int type, refs;
    uint32_t guest;                 // COM object
    uint32_t usage, format, pool;
    // textures
    int width, height, levels, faces;
    uint32_t level_off[6][16];      // offset of each (face, level) in mem
    uint32_t level_pitch[16];
    uint32_t surf[6][16];           // surface COM objects, created on demand
    // buffers & textures: data lives in guest memory
    uint32_t mem, size;
    uint32_t fvf;                   // vertex buffers
    int dirty;                      // guest data changed since the last GL upload
    int screen_copy;                // holds a copy of the rendered screen (CopyRects from a render target)
    int palette_ver;                // palette version used for the last P8 upload
    // GL
    unsigned gl, gl_rb;             // texture/buffer name; renderbuffer for plain render targets
    int gl_w, gl_h;
};

struct Surface {
    int refs;
    uint32_t guest;
    Resource *parent;               // texture owning this level (NULL for standalone surfaces)
    int face, level;
    Resource *own;                  // standalone surface: its own storage (type RT_SURFACE)
    int width, height;
    uint32_t format, usage;
};

typedef struct {
    float diffuse[4], ambient[4], specular[4], emissive[4], power;
} Material;
typedef struct {
    uint32_t type;
    float diffuse[4], specular[4], ambient[4], pos[3], dir[3], range, falloff, att0, att1, att2, theta, phi;
} Light;

typedef struct {
    uint32_t x, y, w, h;
    float minz, maxz;
} Viewport;

typedef struct Device {
    uint32_t guest, d3d;
    int refs;
    int bb_w, bb_h;
    uint32_t bb_fmt, ds_fmt;
    int auto_depth;
    uint32_t hwnd;
    Surface *backbuffer, *autodepth;
    Surface *rt, *ds;               // current render target / depth stencil
    uint32_t rs[256];
    uint32_t tss[8][32];
    float transforms[512][16];      // indexed by D3DTRANSFORMSTATETYPE (WORLD = 256)
    Viewport vp;
    Material mat;
    Light lights[16];
    int light_on[16];
    float clip[6][4];
    Resource *tex[8];
    Resource *stream[16];
    uint32_t stream_stride[16];
    Resource *indices;
    uint32_t base_vertex;
    uint32_t vshader;               // FVF or shader handle
    uint32_t pshader;
    uint32_t palette[256][256];
    int palette_ver[256], cur_palette;
    int in_scene;
    unsigned frame;
} Device;

extern Device *g_dev;

// back end (d3d8_gl.c)
int gl_init(Device *d);
void gl_clear(Device *d, uint32_t count, uint32_t rects, uint32_t flags, uint32_t color, float z, uint32_t stencil);
void gl_draw(Device *d, uint32_t prim, uint32_t start_vertex, uint32_t prim_count);
void gl_draw_indexed(Device *d, uint32_t prim, uint32_t min_index, uint32_t num_vertices, uint32_t start_index, uint32_t prim_count);
void gl_draw_up(Device *d, uint32_t prim, uint32_t prim_count, uint32_t data, uint32_t stride);
void gl_draw_indexed_up(Device *d, uint32_t prim, uint32_t min_index, uint32_t num_vertices, uint32_t prim_count,
                        uint32_t idata, uint32_t ifmt, uint32_t vdata, uint32_t stride);
void gl_present(Device *d);
void gl_release_resource(Resource *r);
void gl_copy_surface(Device *d, Surface *src, const int *srect, Surface *dst, int dx, int dy);
int fmt_bytes(uint32_t fmt);   // bytes per pixel (0 for block formats)
int fmt_is_block(uint32_t fmt);
uint32_t surface_mem(Surface *s, uint32_t *pitch);   // guest address of the surface's pixels
