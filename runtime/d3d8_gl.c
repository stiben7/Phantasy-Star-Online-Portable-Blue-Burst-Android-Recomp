// Direct3D 8 back end on OpenGL ES 3.
//
// Coordinates: everything is rendered into FBOs with row 0 = the top of the D3D surface (clip-space y
// is negated for transformed vertices), so viewports, scissors, render-to-texture and readback all
// use D3D's y-down rows directly. In those window coordinates a triangle that is clockwise on the D3D
// screen has positive area, i.e. counter-clockwise for GL, so D3DCULL_CCW culls GL back faces.
// Present flips once when copying to the window surface.
//
// The fixed-function pipeline (transform, vertex blending, lighting, fog, texture stages, alpha test)
// is generated as GLSL for each combination of the relevant states and cached.
#include "d3d8_impl.h"
#include <EGL/egl.h>
#include <GLES3/gl32.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <pthread.h>
#include <time.h>

static EGLDisplay dpy = EGL_NO_DISPLAY;
static EGLSurface win_surface = EGL_NO_SURFACE, pb_surface = EGL_NO_SURFACE;
static EGLContext ctx = EGL_NO_CONTEXT;
static EGLConfig cfg;
static int surf_w, surf_h;
static unsigned stream_vbo, stream_ibo, vao;
// Anisotropic texture filtering (settings overlay): 1 = off, else 2..16, capped at what the GPU allows.
#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif
volatile int gl_aniso = 1;
static float aniso_max;
#define STREAM_PARTS 3
#define STREAM_VB_PART (24u << 20)
#define STREAM_IB_PART (4u << 20)
static int dump_every;
static const char *dump_dir = "frames";
void *android_window;   // ANativeWindow*, set by the platform layer; NULL = offscreen pbuffer

// The platform thread hands windows over with gl_set_window; the GL thread switches surfaces at the
// next Present. When a window goes away the platform waits (briefly) until the GL thread let go of it.
static pthread_mutex_t win_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t win_cond = PTHREAD_COND_INITIALIZER;
static int win_gen, win_gen_seen;
int gl_view[4];          // where the back buffer lands on the window: x, y (top-left origin), w, h
int gl_bb_w = 640, gl_bb_h = 480;

// ---- screen scaling -----------------------------------------------------------------------------
// The game sees a bb_w x bb_h back buffer; its storage is scr_w x scr_h (native resolution). On the
// back buffer, virtual rects map to the centred 4:3 area (uniform scale scr_s, x offset scr_ox); the
// full-screen viewport maps to the whole surface, and u_xs narrows clip x there: Hor+ for 3D, centred
// 2D, except 2D quads that span the full virtual width, which stretch to the edges.
int gl_target_w, gl_target_h;
int gl_ime_h;                    // soft keyboard height: the picture moves above it   // set by the platform layer (window size); 0 = no scaling
static int scr_w, scr_h, vir_w, vir_h, cur_stretch, cur_anchor;
volatile int gl_hud_wide = 1;   // settings overlay: move the top-left status panel to the screen edge
static float scr_s = 1, scr_ox;
static Surface *scr_bb;
static int is_screen(Device *d, Surface *s) {
    if (!s || !scr_bb || (scr_w == vir_w && scr_h == vir_h)) return 0;
    if (s == d->backbuffer) return 1;
    return s->own && !s->parent && s->width == vir_w && s->height == vir_h && (s->usage & 2);   // D3DUSAGE_DEPTHSTENCIL
}
static int on_screen(Device *d) { return d->rt == d->backbuffer && is_screen(d, d->rt); }
static void map_rect(Device *d, int *x, int *y, int *w, int *h, int *full) {
    *full = *x == 0 && *y == 0 && *w == vir_w && *h == vir_h;
    if (!on_screen(d)) return;
    if (*full) { *w = scr_w; *h = scr_h; return; }
    int x0 = (int)lroundf(scr_ox + (float)*x * scr_s), y0 = (int)lroundf((float)*y * scr_s);
    int x1 = (int)lroundf(scr_ox + (float)(*x + *w) * scr_s), y1 = (int)lroundf((float)(*y + *h) * scr_s);
    *x = x0; *y = y0; *w = x1 - x0; *h = y1 - y0;
}
static void screen_setup(Device *d) {
    vir_w = d->bb_w; vir_h = d->bb_h;
    int tw = gl_target_w, th = gl_target_h;
    const char *res = getenv("PSO_RES");
    if (res) sscanf(res, "%dx%d", &tw, &th);
    if (tw <= 0 || th <= 0) { tw = vir_w; th = vir_h; }
    const char *asp = getenv("PSO_ASPECT");
    if (asp && !strcmp(asp, "4:3")) tw = th * 4 / 3;
    scr_w = tw; scr_h = th;
    scr_s = (float)th / (float)vir_h;
    scr_ox = ((float)tw - (float)vir_w * scr_s) / 2;
    scr_bb = d->backbuffer;
    fprintf(stderr, "[gl] screen %dx%d for a %dx%d game back buffer (scale %.3f, x offset %.1f)\n", scr_w, scr_h, vir_w, vir_h, scr_s, scr_ox);
}
static int surf_w_of(Device *d, Surface *s) { return is_screen(d, s) ? scr_w : s->width; }
static int surf_h_of(Device *d, Surface *s) { return is_screen(d, s) ? scr_h : s->height; }

void gl_set_window(void *w) {
    pthread_mutex_lock(&win_lock);
    android_window = w;
    int gen = ++win_gen;
    if (ctx != EGL_NO_CONTEXT) {   // wait for the GL thread, but not forever (it may not be presenting)
        struct timespec t; clock_gettime(CLOCK_REALTIME, &t); t.tv_sec += 1;
        while (win_gen_seen != gen && pthread_cond_timedwait(&win_cond, &win_lock, &t) == 0) {}
    }
    pthread_mutex_unlock(&win_lock);
}

static void switch_window(void) {   // GL thread
    pthread_mutex_lock(&win_lock);
    if (win_gen_seen != win_gen) {
        eglMakeCurrent(dpy, pb_surface, pb_surface, ctx);
        if (win_surface != EGL_NO_SURFACE && win_surface != pb_surface) eglDestroySurface(dpy, win_surface);
        win_surface = pb_surface;
        if (android_window) {
            EGLSurface s = eglCreateWindowSurface(dpy, cfg, (EGLNativeWindowType)android_window, NULL);
            if (s != EGL_NO_SURFACE) win_surface = s;
            else fprintf(stderr, "[gl] eglCreateWindowSurface failed %x\n", eglGetError());
        }
        eglMakeCurrent(dpy, win_surface, win_surface, ctx);
        eglQuerySurface(dpy, win_surface, EGL_WIDTH, &surf_w);
        eglQuerySurface(dpy, win_surface, EGL_HEIGHT, &surf_h);
        eglSwapInterval(dpy, win_surface == pb_surface ? 0 : 1);
        fprintf(stderr, "[gl] now presenting to %s %dx%d\n", win_surface == pb_surface ? "pbuffer" : "window", surf_w, surf_h);
        win_gen_seen = win_gen;
        pthread_cond_broadcast(&win_cond);
    }
    pthread_mutex_unlock(&win_lock);
}

static float f32u(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
static int on_gl_thread(void) {
    if (eglGetCurrentContext() == ctx) return 1;
    static int warned;
    if (!warned++) fprintf(stderr, "[gl] D3D draw call from a thread without the GL context: skipped\n");
    return 0;
}

// ---- deferred deletion (resources can be released from any thread) ------------------------------
typedef struct { unsigned tex, rb; } Dead;
static Dead dead[4096];
static int ndead;
static pthread_mutex_t dead_lock = PTHREAD_MUTEX_INITIALIZER;
typedef struct { unsigned color, depth, fbo; } Fbo;
static Fbo fbos[256];
static int nfbos;

void gl_release_resource(Resource *r) {
    if (!r) return;
    pthread_mutex_lock(&dead_lock);
    if ((r->gl || r->gl_rb) && ndead < 4096) {
        dead[ndead].tex = r->gl; dead[ndead].rb = r->gl_rb;
        if (r->type == RT_VERTEXBUFFER || r->type == RT_INDEXBUFFER) { dead[ndead].rb = r->gl; dead[ndead].tex = 0; dead[ndead].rb |= 0x80000000u; }
        ndead++;
    }
    r->gl = r->gl_rb = 0;
    pthread_mutex_unlock(&dead_lock);
}
static void flush_dead(void) {
    pthread_mutex_lock(&dead_lock);
    for (int i = 0; i < ndead; i++) {
        unsigned t = dead[i].tex, rb = dead[i].rb;
        if (rb & 0x80000000u) { unsigned b = rb & 0x7FFFFFFFu; glDeleteBuffers(1, &b); continue; }
        for (int k = 0; k < nfbos; k++)
            if ((t && fbos[k].color == t) || (rb && fbos[k].depth == rb)) { glDeleteFramebuffers(1, &fbos[k].fbo); fbos[k--] = fbos[--nfbos]; }
        if (t) glDeleteTextures(1, &t);
        if (rb) glDeleteRenderbuffers(1, &rb);
    }
    ndead = 0;
    pthread_mutex_unlock(&dead_lock);
}

// ---- texture conversion -------------------------------------------------------------------
static void rgb565(uint16_t v, uint8_t *o) { o[0] = (uint8_t)((v >> 11) * 255 / 31); o[1] = (uint8_t)(((v >> 5) & 63) * 255 / 63); o[2] = (uint8_t)((v & 31) * 255 / 31); }
static void dxt_color_block(const uint8_t *b, uint8_t out[16][4], int dxt1) {
    uint16_t c0 = (uint16_t)(b[0] | b[1] << 8), c1 = (uint16_t)(b[2] | b[3] << 8);
    uint8_t pal[4][4];
    rgb565(c0, pal[0]); rgb565(c1, pal[1]); pal[0][3] = pal[1][3] = 255;
    if (c0 > c1 || !dxt1) {
        for (int k = 0; k < 3; k++) { pal[2][k] = (uint8_t)((2 * pal[0][k] + pal[1][k]) / 3); pal[3][k] = (uint8_t)((pal[0][k] + 2 * pal[1][k]) / 3); }
        pal[2][3] = pal[3][3] = 255;
    } else {
        for (int k = 0; k < 3; k++) { pal[2][k] = (uint8_t)((pal[0][k] + pal[1][k]) / 2); pal[3][k] = 0; }
        pal[2][3] = 255; pal[3][3] = 0;
    }
    uint32_t bits = (uint32_t)b[4] | (uint32_t)b[5] << 8 | (uint32_t)b[6] << 16 | (uint32_t)b[7] << 24;
    for (int i = 0; i < 16; i++) memcpy(out[i], pal[(bits >> (2 * i)) & 3], 4);
}
static void decode_dxt(uint32_t fmt, const uint8_t *src, int w, int h, uint8_t *dst) {
    int bs = fmt == FMT_DXT1 ? 8 : 16;
    for (int by = 0; by < (h + 3) / 4; by++)
        for (int bx = 0; bx < (w + 3) / 4; bx++) {
            const uint8_t *b = src + ((size_t)by * (size_t)((w + 3) / 4) + (size_t)bx) * (size_t)bs;
            uint8_t px[16][4];
            dxt_color_block(b + (bs == 16 ? 8 : 0), px, fmt == FMT_DXT1);
            if (fmt == FMT_DXT2 || fmt == FMT_DXT3) {
                for (int i = 0; i < 16; i++) px[i][3] = (uint8_t)(((b[i / 2] >> (4 * (i & 1))) & 15) * 17);
            } else if (fmt == FMT_DXT4 || fmt == FMT_DXT5) {
                uint8_t a[8] = {b[0], b[1]};
                if (a[0] > a[1]) for (int k = 1; k < 7; k++) a[k + 1] = (uint8_t)(((7 - k) * a[0] + k * a[1]) / 7);
                else { for (int k = 1; k < 5; k++) a[k + 1] = (uint8_t)(((5 - k) * a[0] + k * a[1]) / 5); a[6] = 0; a[7] = 255; }
                uint64_t bits = 0;
                for (int k = 0; k < 6; k++) bits |= (uint64_t)b[2 + k] << (8 * k);
                for (int i = 0; i < 16; i++) px[i][3] = a[(bits >> (3 * i)) & 7];
            }
            for (int y = 0; y < 4; y++)
                for (int x = 0; x < 4; x++) {
                    int X = bx * 4 + x, Y = by * 4 + y;
                    if (X < w && Y < h) memcpy(dst + ((size_t)Y * (size_t)w + (size_t)X) * 4, px[y * 4 + x], 4);
                }
        }
}
static void convert_rgba(uint32_t fmt, const uint8_t *src, uint32_t pitch, int w, int h, uint8_t *dst, const uint32_t *pal) {
    if (fmt_is_block(fmt)) { decode_dxt(fmt, src, w, h, dst); return; }
    for (int y = 0; y < h; y++) {
        const uint8_t *s = src + (size_t)y * pitch;
        uint8_t *o = dst + (size_t)y * (size_t)w * 4;
        for (int x = 0; x < w; x++, o += 4) {
            uint16_t v;
            switch (fmt) {
            case FMT_A8R8G8B8: o[0] = s[4 * x + 2]; o[1] = s[4 * x + 1]; o[2] = s[4 * x]; o[3] = s[4 * x + 3]; break;
            case FMT_X8R8G8B8: o[0] = s[4 * x + 2]; o[1] = s[4 * x + 1]; o[2] = s[4 * x]; o[3] = 255; break;
            case FMT_R5G6B5: memcpy(&v, s + 2 * x, 2); rgb565(v, o); o[3] = 255; break;
            case FMT_X1R5G5B5: case FMT_A1R5G5B5:
                memcpy(&v, s + 2 * x, 2);
                o[0] = (uint8_t)(((v >> 10) & 31) * 255 / 31); o[1] = (uint8_t)(((v >> 5) & 31) * 255 / 31); o[2] = (uint8_t)((v & 31) * 255 / 31);
                o[3] = fmt == FMT_A1R5G5B5 ? ((v >> 15) ? 255 : 0) : 255; break;
            case FMT_A4R4G4B4: case FMT_X4R4G4B4:
                memcpy(&v, s + 2 * x, 2);
                o[0] = (uint8_t)(((v >> 8) & 15) * 17); o[1] = (uint8_t)(((v >> 4) & 15) * 17); o[2] = (uint8_t)((v & 15) * 17);
                o[3] = fmt == FMT_A4R4G4B4 ? (uint8_t)((v >> 12) * 17) : 255; break;
            case FMT_A8: o[0] = o[1] = o[2] = 0; o[3] = s[x]; break;
            case FMT_L8: o[0] = o[1] = o[2] = s[x]; o[3] = 255; break;
            case FMT_A8L8: o[0] = o[1] = o[2] = s[2 * x]; o[3] = s[2 * x + 1]; break;
            case FMT_P8: { uint32_t e = pal ? pal[s[x]] : 0; memcpy(o, &e, 4); break; }   // PALETTEENTRY = R,G,B,A bytes
            default: o[0] = 255; o[1] = 0; o[2] = 255; o[3] = 255; break;
            }
        }
    }
}

static void upload_texture(Device *d, Resource *r) {
    int cube = r->type == RT_CUBETEXTURE;
    GLenum target = cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
    int rt = (r->usage & USAGE_RENDERTARGET) != 0;
    if (!r->gl) {
        glGenTextures(1, &r->gl);
        glBindTexture(target, r->gl);
        glTexParameteri(target, GL_TEXTURE_MAX_LEVEL, r->levels - 1);
        glTexStorage2D(target, r->levels, GL_RGBA8, r->width, r->height);
        r->dirty = !rt;
    } else glBindTexture(target, r->gl);
    if (r->format == FMT_P8 && r->palette_ver != d->palette_ver[d->cur_palette] + 1000 * d->cur_palette) r->dirty = 1;
    if (!r->dirty || rt) return;
    size_t max = (size_t)r->width * (size_t)r->height * 4;
    uint8_t *buf = malloc(max ? max : 4);
    for (int f = 0; f < r->faces; f++)
        for (int l = 0; l < r->levels; l++) {
            int w = r->width >> l, h = r->height >> l; if (w < 1) w = 1; if (h < 1) h = 1;
            convert_rgba(r->format, G + r->mem + r->level_off[f][l], r->level_pitch[l], w, h, buf, d->palette[d->cur_palette]);
            glTexSubImage2D(cube ? (GLenum)(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f) : GL_TEXTURE_2D, l, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, buf);
        }
    free(buf);
    r->palette_ver = d->palette_ver[d->cur_palette] + 1000 * d->cur_palette;
    r->dirty = 0;
}

// ---- render targets ---------------------------------------------------------------------------
static unsigned color_tex(Device *d, Surface *s, int *level) {
    *level = 0;
    if (s->parent) { upload_texture(d, s->parent); *level = s->level; return s->parent->gl; }
    Resource *r = s->own;
    if (!r->gl) {
        glGenTextures(1, &r->gl);
        glBindTexture(GL_TEXTURE_2D, r->gl);
        r->gl_w = surf_w_of(d, s); r->gl_h = surf_h_of(d, s);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, r->gl_w, r->gl_h);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }
    return r->gl;
}
static unsigned depth_rb(Device *d, Surface *s) {
    Resource *r = s->own ? s->own : s->parent;
    if (!r->gl_rb) {
        glGenRenderbuffers(1, &r->gl_rb);
        glBindRenderbuffer(GL_RENDERBUFFER, r->gl_rb);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, surf_w_of(d, s), surf_h_of(d, s));
    }
    return r->gl_rb;
}
static void bind_target(Device *d) {
    int level;
    unsigned color = color_tex(d, d->rt, &level), depth = d->ds ? depth_rb(d, d->ds) : 0;
    unsigned key = color ^ ((unsigned)level << 24);
    for (int i = 0; i < nfbos; i++)
        if (fbos[i].color == key && fbos[i].depth == depth) { glBindFramebuffer(GL_FRAMEBUFFER, fbos[i].fbo); return; }
    if (nfbos == 256) { glDeleteFramebuffers(1, &fbos[0].fbo); fbos[0] = fbos[--nfbos]; }
    Fbo *f = &fbos[nfbos++];
    f->color = key; f->depth = depth;
    glGenFramebuffers(1, &f->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, f->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, level);
    if (depth) glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (st != GL_FRAMEBUFFER_COMPLETE) fprintf(stderr, "[gl] framebuffer incomplete %x (rt %dx%d)\n", st, d->rt->width, d->rt->height);
}

// ---- context ------------------------------------------------------------------------------------
int gl_init(Device *d) {
    screen_setup(d);
    const char *e = getenv("D3D_DUMP");
    dump_every = e ? atoi(e) : 0;
    if (getenv("D3D_DUMP_DIR")) dump_dir = getenv("D3D_DUMP_DIR");
    if (dump_every) mkdir(dump_dir, 0755);
    if (ctx == EGL_NO_CONTEXT) {
        dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (!eglInitialize(dpy, NULL, NULL)) { fprintf(stderr, "[gl] eglInitialize failed\n"); return -1; }
        EGLint ca[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                       EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
        EGLint n;
        if (!eglChooseConfig(dpy, ca, &cfg, 1, &n) || n < 1) { fprintf(stderr, "[gl] no EGL config\n"); return -1; }
        EGLint pa[] = {EGL_WIDTH, d->bb_w, EGL_HEIGHT, d->bb_h, EGL_NONE};
        pb_surface = win_surface = eglCreatePbufferSurface(dpy, cfg, pa);
        EGLint xa[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE};
        ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, xa);
        if (!eglMakeCurrent(dpy, win_surface, win_surface, ctx)) { fprintf(stderr, "[gl] eglMakeCurrent failed %x\n", eglGetError()); return -1; }
        surf_w = d->bb_w; surf_h = d->bb_h;
        eglSwapInterval(dpy, 0);
        fprintf(stderr, "[gl] %s / %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
        switch_window();
        glGenBuffers(1, &stream_vbo); glGenBuffers(1, &stream_ibo);
        glGenVertexArrays(1, &vao); glBindVertexArray(vao);
        if (strstr((const char *)glGetString(GL_EXTENSIONS), "texture_filter_anisotropic")) glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &aniso_max);
        fprintf(stderr, "[gl] anisotropic filtering up to %.0fx\n", aniso_max);
    }
    return 0;
}

// ---- shader generation -----------------------------------------------------------------------
typedef struct {
    uint32_t fvf;
    uint8_t rhw, lighting, nlights, normalize, localviewer, specular, colorvertex, blend;
    uint8_t light_type[8], matsrc[4];
    uint8_t fog, fog_table, fog_from_spec, range_fog;
    uint8_t alpha_func, nstages, pad[2];
    struct { uint8_t cop, ca1, ca2, ca0, aop, aa1, aa2, aa0, result, tci, tcgen, ttf, ttype, pad[3]; } st[8];
} ShaderKey;

typedef struct {
    ShaderKey key;
    unsigned prog;
    int u_xs, u_xoff;
    int u_world, u_view, u_proj, u_texm, u_vp, u_mat, u_ambient, u_ldiff, u_lspec, u_lamb, u_lpos, u_ldir, u_latt, u_lspot,
        u_fog, u_fogcolor, u_tfactor, u_aref, u_psize, u_tex[8];
} Program;
static Program progs[2048];
static int nprogs;

typedef struct { char *s; size_t n, cap; } Str;
static void sp(Str *b, const char *fmt, ...) {
    va_list ap;
    for (;;) {
        va_start(ap, fmt);
        int k = vsnprintf(b->s + b->n, b->cap - b->n, fmt, ap);
        va_end(ap);
        if ((size_t)k < b->cap - b->n) { b->n += (size_t)k; return; }
        b->cap = b->cap * 2 + (size_t)k + 64;
        b->s = realloc(b->s, b->cap);
    }
}

static int tc_size(uint32_t fvf, int i) { int c = (int)((fvf >> (16 + 2 * i)) & 3); return c == 0 ? 2 : c == 1 ? 3 : c == 2 ? 4 : 1; }
static int fvf_weights(uint32_t fvf) {
    int p = (int)(fvf & FVF_POSMASK);
    int n = p >= 6 ? (p - 4) / 2 : 0;   // XYZB1 = 6 -> 1
    if (n && (fvf & FVF_LASTBETA_UBYTE4)) n--;
    return n;
}

static const char *arg_expr(int a, char *buf, int stage) {
    const char *base;
    switch (a & 15) {
    case 0: base = "v_diff"; break;
    case 1: base = stage == 0 ? "v_diff" : "cur"; break;
    case 2: base = "tex"; break;
    case 3: base = "u_tfactor"; break;
    case 4: base = "v_spec"; break;
    case 5: base = "tmp"; break;
    default: base = "cur"; break;
    }
    if ((a & 0x20) && (a & 0x10)) sprintf(buf, "(vec4(1.0) - %s.aaaa)", base);
    else if (a & 0x20) sprintf(buf, "%s.aaaa", base);
    else if (a & 0x10) sprintf(buf, "(vec4(1.0) - %s)", base);
    else sprintf(buf, "%s", base);
    return buf;
}
// Expression for a texture op on args a1, a2, a0 (strings); `sw` is ".rgb" or ".a".
static void op_expr(Str *b, int op, const char *a1, const char *a2, const char *a0, const char *sw) {
    switch (op) {
    case 2: sp(b, "(%s)%s", a1, sw); break;
    case 3: sp(b, "(%s)%s", a2, sw); break;
    case 4: sp(b, "(%s)%s * (%s)%s", a1, sw, a2, sw); break;
    case 5: sp(b, "2.0 * (%s)%s * (%s)%s", a1, sw, a2, sw); break;
    case 6: sp(b, "4.0 * (%s)%s * (%s)%s", a1, sw, a2, sw); break;
    case 7: sp(b, "(%s)%s + (%s)%s", a1, sw, a2, sw); break;
    case 8: sp(b, "(%s)%s + (%s)%s - 0.5", a1, sw, a2, sw); break;
    case 9: sp(b, "2.0 * ((%s)%s + (%s)%s - 0.5)", a1, sw, a2, sw); break;
    case 10: sp(b, "(%s)%s - (%s)%s", a1, sw, a2, sw); break;
    case 11: sp(b, "(%s)%s + (%s)%s * (1.0 - (%s)%s)", a1, sw, a2, sw, a1, sw); break;
    case 12: sp(b, "mix((%s)%s, (%s)%s, v_diff.a)", a2, sw, a1, sw); break;
    case 13: sp(b, "mix((%s)%s, (%s)%s, tex.a)", a2, sw, a1, sw); break;
    case 14: sp(b, "mix((%s)%s, (%s)%s, u_tfactor.a)", a2, sw, a1, sw); break;
    case 15: sp(b, "(%s)%s + (%s)%s * (1.0 - tex.a)", a1, sw, a2, sw); break;
    case 16: sp(b, "mix((%s)%s, (%s)%s, cur.a)", a2, sw, a1, sw); break;
    case 18: sp(b, "(%s)%s + (%s).a * (%s)%s", a1, sw, a1, a2, sw); break;
    case 19: sp(b, "(%s)%s * (%s)%s + (%s).a", a1, sw, a2, sw, a1); break;
    case 20: sp(b, "(%s)%s + (1.0 - (%s).a) * (%s)%s", a1, sw, a1, a2, sw); break;
    case 21: sp(b, "(vec4(1.0) - %s)%s * (%s)%s + (%s).a", a1, sw, a2, sw, a1); break;
    case 24: sp(b, "vec4(clamp(dot((%s).rgb - 0.5, (%s).rgb - 0.5) * 4.0, 0.0, 1.0))%s", a1, a2, sw); break;
    case 25: sp(b, "(%s)%s + (%s)%s * (%s)%s", a0, sw, a1, sw, a2, sw); break;
    case 26: sp(b, "mix((%s)%s, (%s)%s, (%s)%s)", a2, sw, a1, sw, a0, sw); break;
    default: sp(b, "(%s)%s", a1, sw); break;
    }
}

static unsigned compile(GLenum type, const char *src) {
    unsigned s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096]; glGetShaderInfoLog(s, sizeof log, NULL, log);
        fprintf(stderr, "[gl] shader compile failed:\n%s\n--- source ---\n%s\n", log, src);
        abort();
    }
    return s;
}

static void gen_shaders(const ShaderKey *k, Str *vs, Str *fs) {
    uint32_t fvf = k->fvf;
    int nw = fvf_weights(fvf), ntc = (int)((fvf >> 8) & 15);
    sp(vs, "#version 300 es\nprecision highp float;\n");
    sp(vs, "layout(location=0) in vec4 a_pos;\nlayout(location=1) in vec4 a_weight;\nlayout(location=2) in vec3 a_normal;\n"
           "layout(location=3) in float a_psize;\nlayout(location=4) in vec4 a_diff;\nlayout(location=5) in vec4 a_spec;\n");
    for (int i = 0; i < ntc; i++) sp(vs, "layout(location=%d) in vec4 a_t%d;\n", 6 + i, i);
    sp(vs, "uniform mat4 u_world[4]; uniform mat4 u_view; uniform mat4 u_proj; uniform mat4 u_texm[8];\n"
           "uniform vec4 u_vp; uniform vec4 u_mat[4]; uniform float u_psize; uniform vec4 u_ambient;\n"
           "uniform vec4 u_ldiff[8]; uniform vec4 u_lspec[8]; uniform vec4 u_lamb[8]; uniform vec3 u_lpos[8]; uniform vec3 u_ldir[8];\n"
           "uniform vec4 u_latt[8]; uniform vec4 u_lspot[8]; uniform vec4 u_fog; uniform float u_xs; uniform float u_xoff;\n"
           "out vec4 v_diff; out vec4 v_spec; out float v_fog;\n");
    for (int s = 0; s < k->nstages; s++) sp(vs, "out vec4 v_tc%d;\n", s);
    sp(vs, "void main() {\n");
    sp(vs, "  vec4 vdiff = %s; vec4 vspec = %s;\n", (fvf & FVF_DIFFUSE) ? "a_diff.zyxw" : "vec4(1.0)", (fvf & FVF_SPECULAR) ? "a_spec.zyxw" : "vec4(0.0)");
    sp(vs, "  vec3 P = vec3(0.0); vec3 N = vec3(0.0);\n");
    if (k->rhw) {
        sp(vs, "  float w = a_pos.w > 0.0 ? 1.0 / a_pos.w : 1.0;\n"
               "  vec2 ndc = (a_pos.xy - u_vp.xy) / u_vp.zw * 2.0 - 1.0;\n  ndc.x = ndc.x * u_xs + u_xoff;\n"
               "  gl_Position = vec4(ndc * w, (a_pos.z * 2.0 - 1.0) * w, w);\n"
               "  P = vec3(0.0, 0.0, w);\n");
    } else {
        int nm = k->blend ? k->blend + 1 : 1;
        if (nm == 1) sp(vs, "  mat4 W = u_world[0];\n");
        else {
            sp(vs, "  float wl = 1.0;\n  mat4 W = mat4(0.0);\n");
            for (int i = 0; i < nm - 1; i++) sp(vs, "  W += u_world[%d] * a_weight[%d]; wl -= a_weight[%d];\n", i, i < nw ? i : 0, i < nw ? i : 0);
            sp(vs, "  W += u_world[%d] * wl;\n", nm - 1);
        }
        sp(vs, "  vec4 vp4 = u_view * (W * vec4(a_pos.xyz, 1.0));\n  P = vp4.xyz;\n"
               "  vec4 clip = u_proj * vp4;\n  gl_Position = vec4(clip.x * u_xs, -clip.y, 2.0 * clip.z - clip.w, clip.w);\n");
        if (fvf & FVF_NORMAL) sp(vs, "  N = mat3(u_view * W) * a_normal;\n%s", k->normalize ? "  N = normalize(N);\n" : "");
    }
    if (k->lighting && !k->rhw) {
        // material colour sources: m[0] diffuse, m[1] specular, m[2] ambient, m[3] emissive
        // (u_mat holds diffuse, ambient, specular, emissive)
        static const int mat_index[4] = {0, 2, 1, 3};
        char m[4][32];
        for (int i = 0; i < 4; i++) {
            int src = k->colorvertex ? k->matsrc[i] : 0;
            if (src == 1 && (fvf & FVF_DIFFUSE)) strcpy(m[i], "vdiff");
            else if (src == 2 && (fvf & FVF_SPECULAR)) strcpy(m[i], "vspec");
            else snprintf(m[i], sizeof m[i], "u_mat[%d]", mat_index[i]);
        }
        sp(vs, "  vec3 amb = u_ambient.rgb, dif = vec3(0.0), spe = vec3(0.0);\n");
        sp(vs, "  vec3 V = %s;\n", k->localviewer ? "normalize(-P)" : "vec3(0.0, 0.0, -1.0)");
        for (int i = 0; i < k->nlights; i++) {
            int t = k->light_type[i];   // 1 point, 2 spot, 3 directional
            sp(vs, "  {\n");
            if (t == 3) sp(vs, "    vec3 L = normalize(-u_ldir[%d]); float att = 1.0;\n", i);
            else {
                sp(vs, "    vec3 Lv = u_lpos[%d] - P; float dist = length(Lv); vec3 L = Lv / max(dist, 1e-6);\n"
                       "    float att = dist > u_latt[%d].w ? 0.0 : 1.0 / max(u_latt[%d].x + u_latt[%d].y * dist + u_latt[%d].z * dist * dist, 1e-6);\n",
                   i, i, i, i, i);
                if (t == 2)
                    sp(vs, "    float rho = dot(-L, normalize(u_ldir[%d]));\n"
                           "    att *= rho > u_lspot[%d].x ? 1.0 : rho <= u_lspot[%d].y ? 0.0 : pow(max((rho - u_lspot[%d].y) / max(u_lspot[%d].x - u_lspot[%d].y, 1e-6), 0.0), u_lspot[%d].z);\n",
                       i, i, i, i, i, i, i);
            }
            sp(vs, "    float ndl = max(dot(N, L), 0.0);\n    amb += u_lamb[%d].rgb * att;\n    dif += u_ldiff[%d].rgb * ndl * att;\n", i, i);
            if (k->specular)
                sp(vs, "    if (ndl > 0.0) spe += u_lspec[%d].rgb * pow(max(dot(N, normalize(L + V)), 0.0), max(u_mat[2].w, 1e-3)) * att;\n", i);
            sp(vs, "  }\n");
        }
        sp(vs, "  v_diff = vec4(clamp(%s.rgb + %s.rgb * amb + %s.rgb * dif, 0.0, 1.0), %s.a);\n", m[3], m[2], m[0], m[0]);
        sp(vs, "  v_spec = vec4(clamp(%s.rgb * spe, 0.0, 1.0), vspec.a);\n", m[1]);
    } else sp(vs, "  v_diff = vdiff; v_spec = vspec;\n");
    // fog factor
    if (k->fog) {
        if (k->fog_from_spec) sp(vs, "  v_fog = vspec.a;\n");
        else {
            sp(vs, "  float fd = %s;\n", k->rhw ? "P.z" : k->range_fog ? "length(P)" : "abs(P.z)");
            if (k->fog == 3) sp(vs, "  v_fog = (u_fog.y - fd) / max(u_fog.y - u_fog.x, 1e-6);\n");
            else if (k->fog == 1) sp(vs, "  v_fog = exp(-u_fog.z * fd);\n");
            else sp(vs, "  v_fog = exp(-(u_fog.z * fd) * (u_fog.z * fd));\n");
        }
    } else sp(vs, "  v_fog = 1.0;\n");
    for (int s = 0; s < k->nstages; s++) {
        int idx = k->st[s].tci, gen = k->st[s].tcgen, ttf = k->st[s].ttf & 0x7F;
        if (gen == 1) sp(vs, "  vec4 tc%d = vec4(N, 1.0);\n", s);
        else if (gen == 2) sp(vs, "  vec4 tc%d = vec4(P, 1.0);\n", s);
        else if (gen == 3) sp(vs, "  vec4 tc%d = vec4(reflect(normalize(P), N), 1.0);\n", s);
        else if (idx < ntc) {
            int n = tc_size(fvf, idx);
            const char *ext[5] = {"", "vec4(a_t%d.x, 1.0, 0.0, 0.0)", "vec4(a_t%d.xy, 1.0, 0.0)", "vec4(a_t%d.xyz, 1.0)", "a_t%d"};
            sp(vs, "  vec4 tc%d = ", s); sp(vs, ext[n], idx); sp(vs, ";\n");
        } else sp(vs, "  vec4 tc%d = vec4(0.0, 0.0, 1.0, 0.0);\n", s);
        if (ttf) sp(vs, "  tc%d = u_texm[%d] * tc%d;\n", s, s, s);
        sp(vs, "  v_tc%d = tc%d;\n", s, s);
    }
    sp(vs, "  gl_PointSize = u_psize;\n}\n");

    sp(fs, "#version 300 es\nprecision highp float;\nin vec4 v_diff; in vec4 v_spec; in float v_fog;\n");
    for (int s = 0; s < k->nstages; s++) {
        sp(fs, "in vec4 v_tc%d;\n", s);
        if (k->st[s].ttype == 2) sp(fs, "uniform samplerCube u_tex%d;\n", s);
        else if (k->st[s].ttype == 1) sp(fs, "uniform sampler2D u_tex%d;\n", s);
    }
    sp(fs, "uniform vec4 u_tfactor; uniform vec4 u_fogcolor; uniform float u_aref;\nout vec4 o_color;\nvoid main() {\n"
           "  vec4 cur = v_diff; vec4 tmp = vec4(0.0); vec4 tex = vec4(1.0);\n");
    for (int s = 0; s < k->nstages; s++) {
        const typeof(k->st[0]) *t = &k->st[s];
        int proj = (t->ttf & 0x80) != 0, cnt = t->ttf & 0x7F;
        const char *pw = cnt == 3 ? "z" : cnt == 4 ? "w" : cnt == 2 ? "y" : "w";
        if (t->ttype == 1) {
            if (proj) sp(fs, "  tex = texture(u_tex%d, v_tc%d.xy / v_tc%d.%s);\n", s, s, s, pw);
            else sp(fs, "  tex = texture(u_tex%d, v_tc%d.xy);\n", s, s);
        } else if (t->ttype == 2) sp(fs, "  tex = texture(u_tex%d, v_tc%d.xyz);\n", s, s);
        else sp(fs, "  tex = vec4(1.0);\n");
        char b1[64], b2[64], b0[64];
        const char *dst = t->result == 5 ? "tmp" : "cur";
        sp(fs, "  { vec3 c = ");
        op_expr(fs, t->cop, arg_expr(t->ca1, b1, s), arg_expr(t->ca2, b2, s), arg_expr(t->ca0, b0, s), ".rgb");
        sp(fs, ";\n    float a = ");
        if (t->aop == 1) sp(fs, "%s.a", s == 0 ? "v_diff" : "cur");
        else op_expr(fs, t->aop, arg_expr(t->aa1, b1, s), arg_expr(t->aa2, b2, s), arg_expr(t->aa0, b0, s), ".a");
        sp(fs, ";\n    %s = clamp(vec4(c, a), 0.0, 1.0); }\n", dst);
    }
    if (k->specular) sp(fs, "  cur.rgb = clamp(cur.rgb + v_spec.rgb, 0.0, 1.0);\n");
    if (k->fog) sp(fs, "  cur.rgb = mix(u_fogcolor.rgb, cur.rgb, clamp(v_fog, 0.0, 1.0));\n");
    static const char *cmp[9] = {"", "false", "<", "==", "<=", ">", "!=", ">=", "true"};
    if (k->alpha_func && k->alpha_func < 8) {
        if (k->alpha_func == 1) sp(fs, "  discard;\n");
        else sp(fs, "  if (!(floor(cur.a * 255.0 + 0.5) %s u_aref)) discard;\n", cmp[k->alpha_func]);
    }
    sp(fs, "  o_color = cur;\n}\n");
}

static Program *get_program(const ShaderKey *k) {
    for (int i = 0; i < nprogs; i++) if (!memcmp(&progs[i].key, k, sizeof *k)) return &progs[i];
    if (nprogs == 2048) { fprintf(stderr, "[gl] program cache full\n"); abort(); }
    Str vs = {0}, fs = {0};
    gen_shaders(k, &vs, &fs);
    unsigned v = compile(GL_VERTEX_SHADER, vs.s), f = compile(GL_FRAGMENT_SHADER, fs.s);
    Program *p = &progs[nprogs++];
    p->key = *k;
    p->prog = glCreateProgram();
    glAttachShader(p->prog, v); glAttachShader(p->prog, f);
    glLinkProgram(p->prog);
    GLint ok; glGetProgramiv(p->prog, GL_LINK_STATUS, &ok);
    if (!ok) { char log[2048]; glGetProgramInfoLog(p->prog, sizeof log, NULL, log); fprintf(stderr, "[gl] link failed: %s\n%s\n%s\n", log, vs.s, fs.s); abort(); }
    glDeleteShader(v); glDeleteShader(f);
    free(vs.s); free(fs.s);
#define U(n) p->n = glGetUniformLocation(p->prog, #n)
    U(u_world); U(u_view); U(u_proj); U(u_texm); U(u_vp); U(u_mat); U(u_ambient); U(u_ldiff); U(u_lspec); U(u_lamb);
    U(u_lpos); U(u_ldir); U(u_latt); U(u_lspot); U(u_fog); U(u_fogcolor); U(u_tfactor); U(u_aref); U(u_psize); U(u_xs); U(u_xoff);
    glUseProgram(p->prog);
    for (int s = 0; s < 8; s++) {
        char n[16]; snprintf(n, sizeof n, "u_tex%d", s);
        p->u_tex[s] = glGetUniformLocation(p->prog, n);
        if (p->u_tex[s] >= 0) glUniform1i(p->u_tex[s], s);
    }
    if (nprogs % 50 == 0) fprintf(stderr, "[gl] %d shader programs\n", nprogs);
    return p;
}

// ---- draw ---------------------------------------------------------------------------------------
static void argb(uint32_t c, float *o) { o[0] = (float)((c >> 16) & 255) / 255; o[1] = (float)((c >> 8) & 255) / 255; o[2] = (float)(c & 255) / 255; o[3] = (float)(c >> 24) / 255; }
static GLenum gl_cmp(uint32_t f) {
    static const GLenum m[9] = {GL_ALWAYS, GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
    return f < 9 ? m[f] : GL_ALWAYS;
}
static GLenum gl_blend(uint32_t b) {
    static const GLenum m[] = {GL_ONE, GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA,
                               GL_ONE_MINUS_DST_ALPHA, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR, GL_SRC_ALPHA_SATURATE, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA};
    return b < 14 ? m[b] : GL_ONE;
}
static GLenum gl_stencil_op(uint32_t o) {
    static const GLenum m[] = {GL_KEEP, GL_KEEP, GL_ZERO, GL_REPLACE, GL_INCR, GL_DECR, GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP};
    return o < 9 ? m[o] : GL_KEEP;
}
static GLenum gl_wrap(uint32_t a) { return a == 2 || a == 5 ? GL_MIRRORED_REPEAT : a == 3 ? GL_CLAMP_TO_EDGE : a == 4 ? GL_CLAMP_TO_BORDER : GL_REPEAT; }

// ---- camera tilt ----------------------------------------------------------------------------
// The right stick's up/down orbits the main camera around what it looks at, to the pitch the player
// chose (dinput.c: cam_hold, while cam_manual). Applied here, to the view matrix used for drawing only (the game's own copy, which it
// may read back, is unchanged): V' = V * T(0,0,dist) * Rx(pitch) * T(0,0,-dist) in D3D row-vector
// convention, the target being at (0,0,-dist) in this right-handed view space. Only the game's main camera view (the matrix at 0xacbf80) is tilted.
// Whether a draw uses that view, and the distance, are decided when the draw is recorded (RState
// tilt_dist): by the time it is drawn the game may have run another tick and moved its camera, and
// a check then would leave some frames untilted, which shook the picture.
extern int cam_manual;
extern float cam_hold, cam_hold_prev;
static int tilt_fixed;          // while replaying: tilt_dist below is the recorded draw's
static float tilt_dist;
static float replay_t = 1;      // blend position of the frame being drawn
static void interp_flush(Device *d);
static int hud_dump_on(void); static int rec_immediate(void);
static float main_view_dist(const float *v) {   // -distance to the camera's target if v is the main view (else 0)
    if (!cam_manual) return 0;
    const float *main_view = (const float *)(G + 0xacbf80);
    for (int i = 0; i < 16; i++) if (fabsf(v[i] - main_view[i]) > 1e-3f) return 0;
    uint32_t cam = LD32(0xa48a54);
    if (!cam || LD32(cam) != 0xafc590u) return 0;
    float e[3], t[3];
    memcpy(e, G + cam + 0x178, 12); memcpy(t, G + cam + 0x184, 12);
    float dist = sqrtf((t[0] - e[0]) * (t[0] - e[0]) + (t[1] - e[1]) * (t[1] - e[1]) + (t[2] - e[2]) * (t[2] - e[2]));
    if (!(dist > 1 && dist < 10000)) return 0;
    return -dist;   // Ninja's view space is right-handed: the camera looks down -z, so the target is at z = -dist
}
static const float *tilted_view(const float *v, float *out) {
    if (!cam_manual) return v;
    float dist = tilt_fixed ? tilt_dist : main_view_dist(v);
    if (dist == 0) return v;
    // the game's pitch in this view (forward y = row 1, column 2), and the turn that reaches the chosen one
    float fy = v[6] > 1 ? 1 : v[6] < -1 ? -1 : v[6];
    float pitch = cam_hold_prev + (cam_hold - cam_hold_prev) * replay_t - asinf(fy);
    if (fabsf(pitch) < 1e-5f) return v;
    float c = cosf(pitch), sn = sinf(pitch);
    // M = T(0,0,-dist) * Rx * T(0,0,dist): a row vector (x,y,z,1) maps to
    // (x, y c - (z-dist) s, y s + (z-dist) c + dist, 1)
    float m[16] = {1, 0, 0, 0,   0, c, sn, 0,   0, -sn, c, 0,   0, dist * sn, dist - dist * c, 1};
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < 4; k++)
            out[r * 4 + k] = v[r * 4] * m[k] + v[r * 4 + 1] * m[4 + k] + v[r * 4 + 2] * m[8 + k] + v[r * 4 + 3] * m[12 + k];
    return out;
}

static void row_vec(const float *v, const float *m, float *o) {   // o = v * M (D3D row vectors)
    for (int j = 0; j < 4; j++) o[j] = v[0] * m[j] + v[1] * m[4 + j] + v[2] * m[8 + j] + v[3] * m[12 + j];
}

static unsigned draws_this_frame;
static int bind_state(Device *d, uint32_t fvf) {
    if (fvf & 1) {
        static int warned;
        if (!warned++) fprintf(stderr, "[gl] programmable vertex shader %08x not supported: draws skipped\n", fvf);
        return 0;
    }
    flush_dead();
    bind_target(d);
    uint32_t *rs = d->rs;
    int rhw = (fvf & FVF_POSMASK) == FVF_XYZRHW;
    int vx = (int)d->vp.x, vy = (int)d->vp.y, vw = (int)d->vp.w, vh = (int)d->vp.h, vfull;
    map_rect(d, &vx, &vy, &vw, &vh, &vfull);
    if (!vfull && !rhw && cur_anchor && on_screen(d)) vx += (int)lroundf((float)cur_anchor * scr_ox);   // a HUD window's 3D
    if (!vfull && on_screen(d) && hud_dump_on() && d->frame % 300 < 2) {
        static int n; static unsigned fr; if (d->frame / 300 != fr) { fr = d->frame / 300; n = 0; }
        if (n++ < 12) fprintf(stderr, "[huddump] small vp %d %d %d %d -> %d %d %d %d rhw %d immediate %d frame %u\n", (int)d->vp.x, (int)d->vp.y,
            (int)d->vp.w, (int)d->vp.h, vx, vy, vw, vh, rhw, rec_immediate(), d->frame);
    }
    glViewport(vx, vy, vw, vh);
    float xs = 1;
    if (vfull && on_screen(d) && !(rhw && cur_stretch)) xs = ((float)vir_w / (float)vir_h) / ((float)scr_w / (float)scr_h);
    if (rhw) glDepthRangef(0, 1); else glDepthRangef(d->vp.minz, d->vp.maxz);
    glDisable(GL_SCISSOR_TEST);
    int depth = rs[7] && d->ds;
    if (depth) { glEnable(GL_DEPTH_TEST); glDepthFunc(gl_cmp(rs[23])); } else glDisable(GL_DEPTH_TEST);
    glDepthMask(depth && rs[14]);
    if (rs[47]) { glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(0, -(float)rs[47]); } else glDisable(GL_POLYGON_OFFSET_FILL);
    if (rs[27]) {
        glEnable(GL_BLEND);
        uint32_t sb = rs[19], db = rs[20];
        if (sb == 12) { sb = 5; db = 6; } else if (sb == 13) { sb = 6; db = 5; }
        glBlendFunc(gl_blend(sb), gl_blend(db));
        uint32_t op = rs[171];
        glBlendEquation(op == 2 ? GL_FUNC_SUBTRACT : op == 3 ? GL_FUNC_REVERSE_SUBTRACT : op == 4 ? GL_MIN : op == 5 ? GL_MAX : GL_FUNC_ADD);
    } else glDisable(GL_BLEND);
    if (rs[22] == 1) glDisable(GL_CULL_FACE);
    else { glEnable(GL_CULL_FACE); glFrontFace(GL_CCW); glCullFace(rs[22] == 3 ? GL_BACK : GL_FRONT); }
    if (rs[52] && d->ds) {
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(gl_cmp(rs[56]), (GLint)rs[57], rs[58]);
        glStencilOp(gl_stencil_op(rs[53]), gl_stencil_op(rs[54]), gl_stencil_op(rs[55]));
        glStencilMask(rs[59]);
    } else glDisable(GL_STENCIL_TEST);
    uint32_t cw = rs[168];
    glColorMask(cw & 1, (cw >> 1) & 1, (cw >> 2) & 1, (cw >> 3) & 1);

    // shader key
    ShaderKey k;
    memset(&k, 0, sizeof k);
    k.fvf = fvf; k.rhw = (uint8_t)rhw;
    k.lighting = (uint8_t)(rs[137] && !rhw);
    if (k.lighting) {
        for (int i = 0; i < 16 && k.nlights < 8; i++)
            if (d->light_on[i]) k.light_type[k.nlights++] = (uint8_t)d->lights[i].type;
        k.normalize = (uint8_t)(rs[143] != 0); k.localviewer = (uint8_t)(rs[142] != 0); k.colorvertex = (uint8_t)(rs[141] != 0);
        k.matsrc[0] = (uint8_t)rs[145]; k.matsrc[1] = (uint8_t)rs[146]; k.matsrc[2] = (uint8_t)rs[147]; k.matsrc[3] = (uint8_t)rs[148];
    } else k.normalize = (uint8_t)(rs[143] != 0);
    k.specular = (uint8_t)(rs[29] != 0);
    uint32_t vb = rs[151];
    k.blend = (uint8_t)(vb >= 1 && vb <= 3 ? vb : 0);
    if (rs[28]) {
        if (rs[35]) { k.fog = (uint8_t)rs[35]; k.fog_table = 1; }
        else if (rs[140] && !rhw) k.fog = (uint8_t)rs[140];
        else { k.fog = 3; k.fog_from_spec = 1; }
        k.range_fog = (uint8_t)(rs[48] != 0);
    }
    k.alpha_func = (uint8_t)(rs[15] ? rs[25] : 0);
    for (int s = 0; s < 8; s++) {
        uint32_t *t = d->tss[s];
        if (t[1] == 1) break;
        typeof(k.st[0]) *o = &k.st[s];
        o->cop = (uint8_t)t[1]; o->ca1 = (uint8_t)t[2]; o->ca2 = (uint8_t)t[3]; o->ca0 = (uint8_t)t[26];
        o->aop = (uint8_t)t[4]; o->aa1 = (uint8_t)t[5]; o->aa2 = (uint8_t)t[6]; o->aa0 = (uint8_t)t[27];
        o->result = (uint8_t)t[28]; o->tci = (uint8_t)(t[11] & 7); o->tcgen = (uint8_t)((t[11] >> 16) & 3);
        o->ttf = (uint8_t)(t[24] & 0x7F);
        Resource *tx = d->tex[s];
        o->ttype = (uint8_t)(!tx ? 0 : tx->type == RT_CUBETEXTURE ? 2 : 1);
        k.nstages = (uint8_t)(s + 1);
    }
    // D3DTTFF_PROJECTED (256) is kept in bit 7 of ttf
    for (int s = 0; s < k.nstages; s++) if (d->tss[s][24] & 256) k.st[s].ttf |= 0x80;
    Program *p = get_program(&k);
    glUseProgram(p->prog);

    // uniforms
    float tv[16];
    const float *view = vfull ? tilted_view(d->transforms[2], tv) : d->transforms[2];   // not the minimap's camera
    if (!rhw) {
        glUniformMatrix4fv(p->u_world, 4, GL_FALSE, d->transforms[256]);
        glUniformMatrix4fv(p->u_view, 1, GL_FALSE, view);
        glUniformMatrix4fv(p->u_proj, 1, GL_FALSE, d->transforms[3]);
    }
    float vp[4] = {(float)d->vp.x, (float)d->vp.y, (float)d->vp.w, (float)d->vp.h};
    glUniform4fv(p->u_vp, 1, vp);
    if (k.nstages) glUniformMatrix4fv(p->u_texm, 8, GL_FALSE, d->transforms[16]);
    float tf[4]; argb(rs[60], tf); glUniform4fv(p->u_tfactor, 1, tf);
    float fc[4]; argb(rs[34], fc); glUniform4fv(p->u_fogcolor, 1, fc);
    float fog[4] = {f32u(rs[36]), f32u(rs[37]), f32u(rs[38]), 0}; glUniform4fv(p->u_fog, 1, fog);
    glUniform1f(p->u_aref, (float)(rs[24] & 255));
    glUniform1f(p->u_psize, (f32u(rs[154]) > 0 ? f32u(rs[154]) : 1.0f) * (on_screen(d) ? scr_s : 1.0f));
    glUniform1f(p->u_xs, xs);
    glUniform1f(p->u_xoff, rhw && cur_anchor && xs < 1 ? (float)cur_anchor * (1 - xs) : 0.0f);
    if (k.lighting) {
        float mat[16] = {0};
        memcpy(mat, d->mat.diffuse, 16); memcpy(mat + 4, d->mat.ambient, 16); memcpy(mat + 8, d->mat.specular, 16); memcpy(mat + 12, d->mat.emissive, 16);
        mat[11] = d->mat.power;   // specular power rides in u_mat[2].w
        glUniform4fv(p->u_mat, 4, mat);
        float amb[4]; argb(rs[139], amb); glUniform4fv(p->u_ambient, 1, amb);
        float ld[32], ls[32], la[32], lp[24], ldir[24], latt[32], lspot[32];
        int n = 0;
        for (int i = 0; i < 16 && n < 8; i++) {
            if (!d->light_on[i]) continue;
            Light *L = &d->lights[i];
            memcpy(ld + 4 * n, L->diffuse, 16); memcpy(ls + 4 * n, L->specular, 16); memcpy(la + 4 * n, L->ambient, 16);
            float pw[4] = {L->pos[0], L->pos[1], L->pos[2], 1}, dw[4] = {L->dir[0], L->dir[1], L->dir[2], 0}, pv[4], dv[4];
            row_vec(pw, view, pv); row_vec(dw, view, dv);
            memcpy(lp + 3 * n, pv, 12); memcpy(ldir + 3 * n, dv, 12);
            latt[4 * n] = L->att0; latt[4 * n + 1] = L->att1; latt[4 * n + 2] = L->att2; latt[4 * n + 3] = L->range > 0 ? L->range : 1e30f;
            lspot[4 * n] = cosf(L->theta / 2); lspot[4 * n + 1] = cosf(L->phi / 2); lspot[4 * n + 2] = L->falloff; lspot[4 * n + 3] = 0;
            n++;
        }
        if (n) {
            glUniform4fv(p->u_ldiff, n, ld); glUniform4fv(p->u_lspec, n, ls); glUniform4fv(p->u_lamb, n, la);
            glUniform3fv(p->u_lpos, n, lp); glUniform3fv(p->u_ldir, n, ldir); glUniform4fv(p->u_latt, n, latt); glUniform4fv(p->u_lspot, n, lspot);
        }
    }
    // textures and samplers
    for (int s = 0; s < k.nstages; s++) {
        Resource *tx = d->tex[s];
        if (!tx) continue;
        glActiveTexture(GL_TEXTURE0 + (GLenum)s);
        upload_texture(d, tx);
        GLenum target = tx->type == RT_CUBETEXTURE ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
        uint32_t *t = d->tss[s];
        glTexParameteri(target, GL_TEXTURE_WRAP_S, (GLint)gl_wrap(t[13]));
        glTexParameteri(target, GL_TEXTURE_WRAP_T, (GLint)gl_wrap(t[14]));
        if (t[13] == 4 || t[14] == 4) { float bc[4]; argb(t[15], bc); glTexParameterfv(target, GL_TEXTURE_BORDER_COLOR, bc); }
        int mag_lin = t[16] >= 2, min_lin = t[17] >= 2, mip = tx->levels > 1 ? (int)t[18] : 0;
        glTexParameteri(target, GL_TEXTURE_MAG_FILTER, mag_lin ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(target, GL_TEXTURE_MIN_FILTER, mip == 0 ? (min_lin ? GL_LINEAR : GL_NEAREST)
                        : mip == 1 ? (min_lin ? GL_LINEAR_MIPMAP_NEAREST : GL_NEAREST_MIPMAP_NEAREST)
                                   : (min_lin ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_LINEAR));
        if (aniso_max > 1) glTexParameterf(target, GL_TEXTURE_MAX_ANISOTROPY_EXT,
                                           min_lin && gl_aniso > 1 ? (gl_aniso < aniso_max ? (float)gl_aniso : aniso_max) : 1.0f);
    }
    glActiveTexture(GL_TEXTURE0);
    draws_this_frame++;
    return 1;
}

// Vertex attributes for an FVF at byte offset `base` of the bound GL_ARRAY_BUFFER.
static uint32_t fvf_stride(uint32_t fvf) {
    uint32_t s = 0, p = fvf & FVF_POSMASK;
    s += p == FVF_XYZRHW ? 16 : p >= 2 ? 12 + 4 * (p >= 6 ? (p - 4) / 2 : 0) : 0;
    if (fvf & FVF_NORMAL) s += 12;
    if (fvf & FVF_PSIZE) s += 4;
    if (fvf & FVF_DIFFUSE) s += 4;
    if (fvf & FVF_SPECULAR) s += 4;
    for (int i = 0; i < (int)((fvf >> 8) & 15); i++) s += 4 * (uint32_t)tc_size(fvf, i);
    return s;
}
static void setup_attribs(uint32_t fvf, uint32_t stride, uintptr_t base) {
    for (int i = 0; i < 14; i++) glDisableVertexAttribArray((GLuint)i);
    uint32_t p = fvf & FVF_POSMASK, off = 0;
#define ATTR(loc, n, type, norm) do { glEnableVertexAttribArray(loc); glVertexAttribPointer(loc, n, type, norm, (GLsizei)stride, (const void *)(base + off)); } while (0)
    if (p == FVF_XYZRHW) { ATTR(0, 4, GL_FLOAT, GL_FALSE); off += 16; }
    else {
        ATTR(0, 3, GL_FLOAT, GL_FALSE); off += 12;
        int nb = p >= 6 ? (int)(p - 4) / 2 : 0;
        if (nb) {
            int nw = fvf_weights(fvf);
            if (nw) ATTR(1, nw, GL_FLOAT, GL_FALSE);
            off += 4 * (uint32_t)nb;
        }
    }
    glVertexAttrib4f(1, 0, 0, 0, 0);
    if (fvf & FVF_NORMAL) { ATTR(2, 3, GL_FLOAT, GL_FALSE); off += 12; }
    if (fvf & FVF_PSIZE) { ATTR(3, 1, GL_FLOAT, GL_FALSE); off += 4; }
    if (fvf & FVF_DIFFUSE) { ATTR(4, 4, GL_UNSIGNED_BYTE, GL_TRUE); off += 4; }
    if (fvf & FVF_SPECULAR) { ATTR(5, 4, GL_UNSIGNED_BYTE, GL_TRUE); off += 4; }
    for (int i = 0; i < (int)((fvf >> 8) & 15) && i < 8; i++) {
        int n = tc_size(fvf, i);
        ATTR((GLuint)(6 + i), n, GL_FLOAT, GL_FALSE);
        off += 4 * (uint32_t)n;
    }
}

static GLenum gl_prim(uint32_t prim, uint32_t count, GLsizei *nverts) {
    switch (prim) {
    case 1: *nverts = (GLsizei)count; return GL_POINTS;
    case 2: *nverts = (GLsizei)(2 * count); return GL_LINES;
    case 3: *nverts = (GLsizei)(count + 1); return GL_LINE_STRIP;
    case 4: *nverts = (GLsizei)(3 * count); return GL_TRIANGLES;
    case 5: *nverts = (GLsizei)(count + 2); return GL_TRIANGLE_STRIP;
    case 6: *nverts = (GLsizei)(count + 2); return GL_TRIANGLE_FAN;
    default: *nverts = 0; return GL_POINTS;
    }
}

static void bind_buffer(GLenum target, Resource *r) {
    if (!r->gl) { glGenBuffers(1, &r->gl); r->dirty = 1; }
    glBindBuffer(target, r->gl);
    if (r->dirty) { glBufferData(target, r->size, G + r->mem, GL_DYNAMIC_DRAW); r->dirty = 0; }
}

// Does this pre-transformed draw span the whole virtual width (backgrounds, fades)? Then stretch it.
// (Moving 2D windows to the screen edges is decided per frame: hud_groups.)
static void rhw_span(Device *d, const uint8_t *base, uint32_t stride, uint32_t first, uint32_t n) {
    cur_stretch = 0;
    if ((d->vshader & FVF_POSMASK) != FVF_XYZRHW || !on_screen(d) || !stride || n > 65536) return;
    float lo = 1e30f, hi = -1e30f;
    for (uint32_t i = 0; i < n; i++) {
        float x; memcpy(&x, base + (size_t)(first + i) * stride, 4);
        if (x < lo) lo = x;
        if (x > hi) hi = x;
    }
    cur_stretch = lo <= 1.0f && hi >= (float)vir_w - 1.0f;
}
static uint32_t prim_verts(uint32_t prim, uint32_t count) {
    return prim == 1 ? count : prim == 2 ? count * 2 : prim == 3 ? count + 1 : prim == 4 ? count * 3 : count + 2;
}

static void x_draw(Device *d, uint32_t prim, uint32_t start, uint32_t count) {
    if (!count || !d->stream[0]) return;
    rhw_span(d, G + d->stream[0]->mem, d->stream_stride[0] ? d->stream_stride[0] : fvf_stride(d->vshader), start, prim_verts(prim, count));
    if (!bind_state(d, d->vshader)) return;
    uint32_t stride = d->stream_stride[0] ? d->stream_stride[0] : fvf_stride(d->vshader);
    bind_buffer(GL_ARRAY_BUFFER, d->stream[0]);
    setup_attribs(d->vshader, stride, 0);
    GLsizei n; GLenum mode = gl_prim(prim, count, &n);
    glDrawArrays(mode, (GLint)start, n);
}
static void x_draw_indexed(Device *d, uint32_t prim, uint32_t min_index, uint32_t num_vertices, uint32_t start_index, uint32_t count) {
    if (!count || !d->stream[0] || !d->indices) return;
    rhw_span(d, G + d->stream[0]->mem, d->stream_stride[0] ? d->stream_stride[0] : fvf_stride(d->vshader), d->base_vertex + min_index, num_vertices);
    if (!bind_state(d, d->vshader)) return;
    uint32_t stride = d->stream_stride[0] ? d->stream_stride[0] : fvf_stride(d->vshader);
    bind_buffer(GL_ARRAY_BUFFER, d->stream[0]);
    setup_attribs(d->vshader, stride, (uintptr_t)d->base_vertex * stride);
    bind_buffer(GL_ELEMENT_ARRAY_BUFFER, d->indices);
    int i32 = d->indices->format == FMT_INDEX32;
    GLsizei n; GLenum mode = gl_prim(prim, count, &n);
    glDrawElements(mode, n, i32 ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT, (const void *)(uintptr_t)(start_index * (i32 ? 4u : 2u)));
    (void)min_index; (void)num_vertices;
}
// Vertices and indices that come from game memory (DrawPrimitiveUP and friends). Re-specifying a
// buffer per draw (glBufferData) cost most of a frame in busy areas, and mapping per draw is worse
// still (a cache flush in the kernel each time). So with GL_EXT_buffer_storage one buffer of each kind
// stays mapped for good, split in STREAM_PARTS parts: each presented frame writes into its own part,
// and a fence keeps a part from being rewritten before the GPU has read it. Without the extension,
// or when a frame outgrows its part, draws fall back to glBufferData on a buffer of their own.
static int stream_persist = -1;
static unsigned svb, sib;              // the persistent buffers
static uint8_t *svb_map, *sib_map;
static GLsync stream_fence[STREAM_PARTS];
static int stream_part;
static size_t stream_vb_pos, stream_ib_pos;
static void stream_init(void) {
    stream_persist = 0;
    if (getenv("PSO_STREAM_PERSIST") && !atoi(getenv("PSO_STREAM_PERSIST"))) return;
    const char *ext = (const char *)glGetString(GL_EXTENSIONS);
    void (*storage)(GLenum, GLsizeiptr, const void *, GLbitfield) =
        (void (*)(GLenum, GLsizeiptr, const void *, GLbitfield))eglGetProcAddress("glBufferStorageEXT");
    if (!ext || !strstr(ext, "GL_EXT_buffer_storage") || !storage) { fprintf(stderr, "[gl] no buffer storage: per-draw uploads\n"); return; }
    const GLbitfield f = GL_MAP_WRITE_BIT | 0x0040 /* PERSISTENT */ | 0x0080 /* COHERENT */;
    glGenBuffers(1, &svb); glGenBuffers(1, &sib);
    glBindBuffer(GL_ARRAY_BUFFER, svb);
    storage(GL_ARRAY_BUFFER, (GLsizeiptr)STREAM_VB_PART * STREAM_PARTS, NULL, f);
    svb_map = glMapBufferRange(GL_ARRAY_BUFFER, 0, (GLsizeiptr)STREAM_VB_PART * STREAM_PARTS, f);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sib);
    storage(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)STREAM_IB_PART * STREAM_PARTS, NULL, f);
    sib_map = glMapBufferRange(GL_ELEMENT_ARRAY_BUFFER, 0, (GLsizeiptr)STREAM_IB_PART * STREAM_PARTS, f);
    stream_persist = svb_map && sib_map;
    fprintf(stderr, "[gl] streamed vertices: %s\n", stream_persist ? "persistent buffer" : "per-draw uploads (map failed)");
}
// Binds the buffer the data went into and returns its offset there.
static size_t stream_put(GLenum target, const void *src, size_t size) {
    int vb = target == GL_ARRAY_BUFFER;
    if (stream_persist < 0) stream_init();
    if (stream_persist) {
        size_t part = vb ? STREAM_VB_PART : STREAM_IB_PART, *pos = vb ? &stream_vb_pos : &stream_ib_pos;
        size_t at = (*pos + 15) & ~(size_t)15;
        if (at + size <= part) {
            *pos = at + size;
            at += (size_t)stream_part * part;
            memcpy((vb ? svb_map : sib_map) + at, src, size);
            glBindBuffer(target, vb ? svb : sib);
            return at;
        }
    }
    glBindBuffer(target, vb ? stream_vbo : stream_ibo);
    glBufferData(target, (GLsizeiptr)size, src, GL_STREAM_DRAW);
    return 0;
}
// After a frame is presented: fence its part and move to the next one, waiting for the GPU if needed.
static void stream_frame_end(void) {
    if (stream_persist <= 0) return;
    if (stream_fence[stream_part]) glDeleteSync(stream_fence[stream_part]);
    stream_fence[stream_part] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    stream_part = (stream_part + 1) % STREAM_PARTS;
    if (stream_fence[stream_part]) {
        glClientWaitSync(stream_fence[stream_part], GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
        glDeleteSync(stream_fence[stream_part]); stream_fence[stream_part] = 0;
    }
    stream_vb_pos = stream_ib_pos = 0;
}

static void x_draw_up(Device *d, uint32_t prim, uint32_t count, const uint8_t *data, uint32_t stride) {
    if (!count) return;
    rhw_span(d, data, stride, 0, prim_verts(prim, count));
    if (!bind_state(d, d->vshader)) return;
    GLsizei n; GLenum mode = gl_prim(prim, count, &n);
    size_t at = stream_put(GL_ARRAY_BUFFER, data, (size_t)n * stride);
    setup_attribs(d->vshader, stride, at);
    glDrawArrays(mode, 0, n);
}
static void x_draw_indexed_up(Device *d, uint32_t prim, uint32_t min_index, uint32_t num_vertices, uint32_t count,
                              const uint8_t *idata, uint32_t ifmt, const uint8_t *vdata, uint32_t stride) {
    if (!count) return;
    rhw_span(d, vdata, stride, min_index, num_vertices);
    if (!bind_state(d, d->vshader)) return;
    GLsizei n; GLenum mode = gl_prim(prim, count, &n);
    int i32 = ifmt == FMT_INDEX32;
    size_t vat = stream_put(GL_ARRAY_BUFFER, vdata, (size_t)(min_index + num_vertices) * stride);
    setup_attribs(d->vshader, stride, vat);
    size_t iat = stream_put(GL_ELEMENT_ARRAY_BUFFER, idata, (size_t)n * (i32 ? 4 : 2));
    glDrawElements(mode, n, i32 ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT, (const void *)(uintptr_t)iat);
}

// rects: host copy of `count` D3DRECTs (or NULL)
static void x_clear(Device *d, uint32_t count, const int32_t *rects, uint32_t flags, uint32_t color, float z, uint32_t stencil) {
    flush_dead();
    bind_target(d);
    GLbitfield m = 0;
    if (flags & 1) { float c[4]; argb(color, c); glClearColor(c[0], c[1], c[2], c[3]); glColorMask(1, 1, 1, 1); m |= GL_COLOR_BUFFER_BIT; }
    if ((flags & 2) && d->ds) { glClearDepthf(z); glDepthMask(1); m |= GL_DEPTH_BUFFER_BIT; }
    if ((flags & 4) && d->ds) { glClearStencil((GLint)stencil); glStencilMask(0xFFFFFFFFu); m |= GL_STENCIL_BUFFER_BIT; }
    glEnable(GL_SCISSOR_TEST);
    uint32_t n = count && rects ? count : 1;
    for (uint32_t i = 0; i < n; i++) {
        int x0 = (int)d->vp.x, y0 = (int)d->vp.y, x1 = x0 + (int)d->vp.w, y1 = y0 + (int)d->vp.h;
        if (count && rects) {
            const int32_t *r = rects + 4 * i;
            if (r[0] > x0) x0 = r[0];
            if (r[1] > y0) y0 = r[1];
            if (r[2] < x1) x1 = r[2];
            if (r[3] < y1) y1 = r[3];
        }
        if (x1 <= x0 || y1 <= y0) continue;
        int cx = x0, cy = y0, cw = x1 - x0, ch = y1 - y0, cfull;
        map_rect(d, &cx, &cy, &cw, &ch, &cfull);
        if (!cfull && cur_anchor && on_screen(d)) cx += (int)lroundf((float)cur_anchor * scr_ox);   // a HUD window's own clear
        glScissor(cx, cy, cw, ch);
        glClear(m);
    }
    glDisable(GL_SCISSOR_TEST);
}

void gl_copy_surface(Device *d, Surface *src, const int *r, Surface *dst, int dx, int dy) {
    if (!on_gl_thread()) return;
    interp_flush(d);
    static int warned;
    if (!warned++) fprintf(stderr, "[gl] CopyRects between GPU surfaces: using framebuffer blit\n");
    if (dst->parent) dst->parent->screen_copy = 1; else if (dst->own) dst->own->screen_copy = 1;
    Surface *ort = d->rt, *ods = d->ds;
    d->ds = NULL;
    d->rt = src; bind_target(d);
    GLint read_fbo; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &read_fbo);
    d->rt = dst; bind_target(d);
    GLint draw_fbo; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &draw_fbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)read_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)draw_fbo);
    int sx = r[0], sy = r[1], sw = r[2] - r[0], sh = r[3] - r[1], tx = dx, ty = dy, tw = sw, th = sh, f1, f2;
    d->rt = src; if (is_screen(d, src)) map_rect(d, &sx, &sy, &sw, &sh, &f1);
    d->rt = dst; if (is_screen(d, dst)) map_rect(d, &tx, &ty, &tw, &th, &f2);
    glBlitFramebuffer(sx, sy, sx + sw, sy + sh, tx, ty, tx + tw, ty + th, GL_COLOR_BUFFER_BIT,
                      sw == tw && sh == th ? GL_NEAREST : GL_LINEAR);
    d->rt = ort; d->ds = ods;
}

// ---- present & frame dumps -----------------------------------------------------------------------
static uint32_t crc_table[256];
static uint32_t crc32_(uint32_t c, const uint8_t *p, size_t n) {
    if (!crc_table[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t v = i; for (int k = 0; k < 8; k++) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1; crc_table[i] = v; }
    c = ~c;
    while (n--) c = crc_table[(c ^ *p++) & 255] ^ (c >> 8);
    return ~c;
}
static void put32be(FILE *f, uint32_t v) { uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}; fwrite(b, 1, 4, f); }
static void png_chunk(FILE *f, const char *type, const uint8_t *data, uint32_t n) {
    put32be(f, n); fwrite(type, 1, 4, f); if (n) fwrite(data, 1, n, f);
    uint32_t c = crc32_(0, (const uint8_t *)type, 4); c = crc32_(c, data, n); put32be(f, c);
}
// Uncompressed (stored-deflate) RGB PNG.
static void write_png(const char *path, const uint8_t *rgba, int w, int h) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    uint8_t ihdr[13] = {(uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w, (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h, 8, 2, 0, 0, 0};
    png_chunk(f, "IHDR", ihdr, 13);
    size_t raw_n = (size_t)h * (size_t)(1 + 3 * w);
    uint8_t *raw = malloc(raw_n);
    for (int y = 0; y < h; y++) {
        uint8_t *o = raw + (size_t)y * (size_t)(1 + 3 * w);
        *o++ = 0;
        for (int x = 0; x < w; x++) { memcpy(o, rgba + ((size_t)y * (size_t)w + (size_t)x) * 4, 3); o += 3; }
    }
    size_t nblk = (raw_n + 65534) / 65535, z_n = 2 + raw_n + 5 * nblk + 4;
    uint8_t *z = malloc(z_n), *q = z;
    *q++ = 0x78; *q++ = 0x01;
    uint32_t a = 1, b2 = 0;
    for (size_t i = 0; i < raw_n; i++) { a = (a + raw[i]) % 65521; b2 = (b2 + a) % 65521; }
    for (size_t off = 0; off < raw_n; off += 65535) {
        size_t len = raw_n - off < 65535 ? raw_n - off : 65535;
        *q++ = off + len == raw_n; *q++ = (uint8_t)len; *q++ = (uint8_t)(len >> 8); *q++ = (uint8_t)~len; *q++ = (uint8_t)(~len >> 8);
        memcpy(q, raw + off, len); q += len;
    }
    uint32_t ad = b2 << 16 | a;
    *q++ = (uint8_t)(ad >> 24); *q++ = (uint8_t)(ad >> 16); *q++ = (uint8_t)(ad >> 8); *q++ = (uint8_t)ad;
    png_chunk(f, "IDAT", z, (uint32_t)(q - z));
    png_chunk(f, "IEND", NULL, 0);
    fclose(f); free(raw); free(z);
}

static unsigned shown_frames;
static unsigned ist_cmds, ist_match, ist_vblend, ist_vcut;   // blending stats for the log
static void x_present(Device *d) {
    shown_frames++;
    flush_dead();
    Surface *ort = d->rt, *ods = d->ds;
    d->rt = d->backbuffer; d->ds = NULL;
    bind_target(d);
    d->rt = ort; d->ds = ods;
    GLint fbo; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
    int bw = surf_w_of(d, d->backbuffer), bh = surf_h_of(d, d->backbuffer);
    if (dump_every && d->frame % (unsigned)dump_every == 0) {
        uint8_t *px = malloc((size_t)bw * (size_t)bh * 4);
        glReadPixels(0, 0, bw, bh, GL_RGBA, GL_UNSIGNED_BYTE, px);
        char path[512]; snprintf(path, sizeof path, "%s/frame_%05u.png", dump_dir, d->frame);
        write_png(path, px, bw, bh);
        free(px);
    }
    switch_window();
    gl_bb_w = d->bb_w; gl_bb_h = d->bb_h;
    if (win_surface != pb_surface) {   // aspect-fit, black bars
        eglQuerySurface(dpy, win_surface, EGL_WIDTH, &surf_w);
        eglQuerySurface(dpy, win_surface, EGL_HEIGHT, &surf_h);
        int avail_h = surf_h - (gl_ime_h > 0 && gl_ime_h < surf_h * 3 / 4 ? gl_ime_h : 0);
        int w = surf_w, h = avail_h;
        if ((long)w * bh > (long)h * bw) w = (int)((long)h * bw / bh);
        else h = (int)((long)w * bh / bw);
        int x = (surf_w - w) / 2, y = (avail_h - h) / 2;
        // touch maps to the game's virtual screen, which is the centred 4:3 part of the back buffer
        float k = (float)w / (float)bw;
        gl_view[0] = x + (int)lroundf(scr_ox * k); gl_view[1] = y;
        gl_view[2] = (int)lroundf((float)vir_w * scr_s * k); gl_view[3] = h;
        glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        glDisable(GL_SCISSOR_TEST);
        glColorMask(1, 1, 1, 1);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glBlitFramebuffer(0, 0, bw, bh, x, surf_h - y, x + w, surf_h - y - h, GL_COLOR_BUFFER_BIT, bw == w && bh == h ? GL_NEAREST : GL_LINEAR);
        if (dump_every && d->frame % (unsigned)dump_every == 0) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
            uint8_t *px = malloc((size_t)surf_w * (size_t)surf_h * 4);
            glReadPixels(0, 0, surf_w, surf_h, GL_RGBA, GL_UNSIGNED_BYTE, px);
            char path[512]; snprintf(path, sizeof path, "%s/win_%05u.png", dump_dir, d->frame);
            write_png(path, px, surf_w, surf_h);
            free(px);
            fprintf(stderr, "[gl] present blit %dx%d -> (%d,%d %dx%d) of %dx%d\n", bw, bh, x, y, w, h, surf_w, surf_h);
        }
        eglSwapBuffers(dpy, win_surface);
        stream_frame_end();
    }
    static struct timespec t0;
    static unsigned last_frame;
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    if (!t0.tv_sec) t0 = t;
    double dt = (double)(t.tv_sec - t0.tv_sec) + (double)(t.tv_nsec - t0.tv_nsec) * 1e-9;
    if (dt >= 5.0) {
        static unsigned last_shown;
        if (ist_cmds) fprintf(stderr, "[gl] blending: %u%% of draws matched, views %u blended / %u cut\n", ist_match * 100 / ist_cmds, ist_vblend, ist_vcut);
        ist_cmds = ist_match = ist_vblend = ist_vcut = 0;
        fprintf(stderr, "[gl] frame %u: %.1f game fps, %.1f shown fps, %u draws last frame, %d programs\n", d->frame, (double)(d->frame - last_frame) / dt,
                (double)(shown_frames - last_shown) / dt, draws_this_frame, nprogs);
        t0 = t; last_frame = d->frame; last_shown = shown_frames;
    }
    draws_this_frame = 0;
    GLenum err = glGetError();
    if (err) { static int n; if (n++ < 10) fprintf(stderr, "[gl] GL error %x at frame %u\n", err, d->frame); }
}

// ---- frame interpolation ---------------------------------------------------------------------------
// The game ticks at 30 Hz. To show more frames than that, each tick's draw calls are recorded with
// the state they use instead of being drawn. At Present the frame is replayed once per displayed
// frame: first blended with the previous tick (matrices and dynamic vertex positions moved part of the
// way, draw by draw), then as the game drew it. Draws are matched between ticks by what they draw
// (buffers, texture, primitive counts, target) and their order among draws like them. Anything that
// can't wait (a surface copy, a resource the recording uses being freed) draws the frame at once, and
// that tick is shown without blending. PSO_INTERP = frames shown per tick (default 2; 1 = off).
typedef struct {
    uint32_t rs[256];
    uint32_t tss[8][32];
    float view[16], proj[16], world[4][16], texm[8][16];
    Viewport vp;
    Material mat;
    Light lights[16];
    int light_on[16];
    float clip[6][4];
    Resource *tex[8], *stream0, *indices;
    uint32_t stride0, base_vertex, vshader, pshader;
    Surface *rt, *ds;
    int cur_palette;
    float tilt_dist;   // camera tilt: -distance to the target if this draw uses the main camera view, else 0
} RState;
enum { RC_DRAW, RC_DRAW_IDX, RC_DRAW_UP, RC_DRAW_IDX_UP, RC_CLEAR };
typedef struct {
    uint8_t type;
    uint32_t a[6];
    float z;
    size_t voff, vlen, ioff, ilen;
    uint32_t state;
    uint64_t key;
    int match;
    int8_t anchor;   // widescreen HUD: -1 = drawn against the left screen edge, +1 the right, 0 centred
    uint32_t ra[4];  // PSO_DRAW_TRACE: return addresses found on the guest stack at the draw
} RCmd;
typedef struct {
    RCmd *cmd; int ncmd, capcmd;
    RState *st; int nst, capst;
    uint8_t *data; size_t ndata, capdata;
    int immediate, valid;
} RFrame;
static RFrame rf[2];
static int rcur, interp_k = -1;
volatile int gl_interp_want;   // a new frames-per-tick from the settings overlay, applied between ticks

static int interp_frames(void) {
    if (interp_k < 0) { const char *e = getenv("PSO_INTERP"); interp_k = e ? atoi(e) : 2; if (interp_k < 1) interp_k = 1; if (interp_k > 8) interp_k = 8;
        fprintf(stderr, "[gl] %d frames shown per game tick\n", interp_k); }
    return interp_k;
}
int gl_interp_get(void) { return gl_interp_want ? gl_interp_want : interp_frames(); }
static int rec_immediate(void) { return rf[rcur].immediate; }
static int rec_active(void) { return (interp_frames() > 1 || gl_hud_wide) && !rf[rcur].immediate; }

// ---- widescreen HUD
// The game lays its 2D out in a 4:3 area, which is drawn centred on the wide screen. With the
// whole frame recorded, its 2D draws are grouped into windows (pieces that overlap or touch, so a
// menu's frame, text and highlight stay one group); a window lying wholly in the left part of the
// 4:3 area is drawn against the left screen edge, one wholly in the right part against the right
// edge, and anything spanning the middle stays where it is. Nothing gets split from its window.
static int draw_trace_on(void);
static int hud_box(Device *d, const RFrame *f, const RCmd *c, float *b) {
    const RState *s = &f->st[c->state];
    if (s->rt != d->backbuffer || !is_screen(d, s->rt) || c->type > RC_CLEAR || (c->type == RC_CLEAR && c->vlen)) return 0;
    if (c->type == RC_CLEAR || (s->vshader & FVF_POSMASK) != FVF_XYZRHW) {   // (and the clear of that window's depth before it)
        // 3D drawn into a window of its own (the minimap's map, in a 128x128 viewport) is a piece of the
        // HUD as big as that window, so it moves with the frame drawn around it
        if (s->vp.x == 0 && s->vp.y == 0 && s->vp.w == (uint32_t)vir_w && s->vp.h == (uint32_t)vir_h) return 0;
        b[0] = (float)s->vp.x; b[1] = (float)s->vp.y; b[2] = (float)(s->vp.x + s->vp.w); b[3] = (float)(s->vp.y + s->vp.h);
        return 1;
    }
    const uint8_t *base; uint32_t stride, first = 0, n;
    if (c->type == RC_DRAW_UP || c->type == RC_DRAW_IDX_UP) {
        stride = c->type == RC_DRAW_UP ? c->a[3] : c->a[5];
        base = f->data + c->voff; n = stride ? (uint32_t)(c->vlen / stride) : 0;
    } else if (c->type == RC_DRAW || c->type == RC_DRAW_IDX) {
        if (!s->stream0) return 0;
        stride = s->stride0 ? s->stride0 : fvf_stride(s->vshader);
        base = G + s->stream0->mem;
        if (c->type == RC_DRAW) { first = c->a[1]; n = prim_verts(c->a[0], c->a[2]); }
        else { first = s->base_vertex + c->a[1]; n = c->a[2]; }
        if (stride && (size_t)(first + n) * stride > s->stream0->size) return 0;
    } else return 0;
    if (!n || stride < 8 || n > 65536) return 0;
    b[0] = b[1] = 1e30f; b[2] = b[3] = -1e30f;
    for (uint32_t i = 0; i < n; i++) {
        float xy[2]; memcpy(xy, base + (size_t)(first + i) * stride, 8);
        if (xy[0] < b[0]) b[0] = xy[0];
        if (xy[1] < b[1]) b[1] = xy[1];
        if (xy[0] > b[2]) b[2] = xy[0];
        if (xy[1] > b[3]) b[3] = xy[1];
    }
    if (b[2] - b[0] < 0.5f || b[3] - b[1] < 0.5f) return 0;   // zero-size: draws nothing, joins nothing (the
                                                             // dialogue's edge strips linked the panel to the middle)
    return !(b[0] <= 1.0f && b[2] >= (float)vir_w - 1.0f);   // full-width backgrounds stretch instead
}
// PSO_HUD_DUMP=1: every 300 frames, list the transformed (non-rhw) draws on the screen with their
// viewport, whether the projection is orthographic, and their box in 640x480 units (diagnostics).
static int hud_dump_on(void) { static int on = -1; if (on < 0) { const char *e = getenv("PSO_HUD_DUMP"); on = e && atoi(e); } return on; }
static void hud_dump(Device *d, const RFrame *f) {
    static int on = -1, frame;
    if (on < 0) { const char *e = getenv("PSO_HUD_DUMP"); on = e && atoi(e); }
    if (!on || ++frame % 300) return;
    fprintf(stderr, "[huddump] frame %d: %d draws\n", frame, f->ncmd);
    for (int i = 0; i < f->ncmd; i++) {
        const RCmd *c = &f->cmd[i]; const RState *s = &f->st[c->state];
        if (!is_screen(d, s->rt)) {
            fprintf(stderr, "[huddump] %d offscreen rt %p %ux%u type %d rhw %d vp %d %d %d %d\n", i, (void *)s->rt, s->rt ? s->rt->width : 0,
                    s->rt ? s->rt->height : 0, c->type, (s->vshader & FVF_POSMASK) == FVF_XYZRHW, (int)s->vp.x, (int)s->vp.y, (int)s->vp.w, (int)s->vp.h);
            continue;
        }
        if ((s->vshader & FVF_POSMASK) == FVF_XYZRHW) {
            float hb[4];
            if (hud_box(d, f, c, hb))
                fprintf(stderr, "[huddump] %d 2d type %d box %.0f %.0f %.0f %.0f tex %p rt? %d anchor %d blend %u/%u/%u\n", i, c->type, hb[0], hb[1], hb[2], hb[3],
                        (void *)s->tex[0], s->tex[0] && (s->tex[0]->usage & 1), c->anchor, s->rs[27], s->rs[19], s->rs[20]);
            else {
                float v0[4] = {0}; uint32_t st = 0, nv = 0;
                if (c->type == RC_DRAW_UP || c->type == RC_DRAW_IDX_UP) {
                    st = c->type == RC_DRAW_UP ? c->a[3] : c->a[5]; nv = st ? (uint32_t)(c->vlen / st) : 0;
                    if (nv) memcpy(v0, f->data + c->voff, 16);
                }
                fprintf(stderr, "[huddump] %d 2d-nobox type %d prim %u cnt %u stride %u nv %u v0 %g %g %g %g stream %p rt %d tex %p\n", i, c->type, c->a[0], c->a[1],
                        st, nv, v0[0], v0[1], v0[2], v0[3], (void *)s->stream0, s->rt == d->backbuffer, (void *)s->tex[0]);
            }
            continue;
        }
        const float *p = s->proj;
        int ortho = p[3] == 0 && p[7] == 0 && p[11] == 0 && p[15] == 1;
        const uint8_t *base = NULL; uint32_t stride = 0, first = 0, n = 0;
        if (c->type == RC_DRAW_UP || c->type == RC_DRAW_IDX_UP) {
            stride = c->type == RC_DRAW_UP ? c->a[3] : c->a[5]; base = f->data + c->voff; n = stride ? (uint32_t)(c->vlen / stride) : 0;
        } else if ((c->type == RC_DRAW || c->type == RC_DRAW_IDX) && s->stream0) {
            stride = s->stride0 ? s->stride0 : fvf_stride(s->vshader); base = G + s->stream0->mem;
            if (c->type == RC_DRAW) { first = c->a[1]; n = prim_verts(c->a[0], c->a[2]); } else { first = s->base_vertex + c->a[1]; n = c->a[2]; }
            if ((size_t)(first + n) * stride > s->stream0->size) n = 0;
        }
        float b[4] = {1e30f, 1e30f, -1e30f, -1e30f};
        float m[16], wv[16];
        for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) {
            float a = 0; for (int j = 0; j < 4; j++) a += s->world[0][r * 4 + j] * s->view[j * 4 + k]; wv[r * 4 + k] = a; }
        for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) {
            float a = 0; for (int j = 0; j < 4; j++) a += wv[r * 4 + j] * p[j * 4 + k]; m[r * 4 + k] = a; }
        for (uint32_t v = 0; v < n && v < 4096; v++) {
            float q[3]; memcpy(q, base + (size_t)(first + v) * stride, 12);
            float o[4]; for (int k = 0; k < 4; k++) o[k] = q[0] * m[k] + q[1] * m[4 + k] + q[2] * m[8 + k] + m[12 + k];
            if (o[3] <= 1e-6f) continue;
            float sx = s->vp.x + (o[0] / o[3] + 1) * 0.5f * s->vp.w, sy = s->vp.y + (1 - o[1] / o[3]) * 0.5f * s->vp.h;
            if (sx < b[0]) b[0] = sx; if (sy < b[1]) b[1] = sy; if (sx > b[2]) b[2] = sx; if (sy > b[3]) b[3] = sy;
        }
        if (b[0] > 1e20f && n) {
            static int shown;
            if (shown++ < 3) {
                float q[3]; memcpy(q, base + (size_t)first * stride, 12);
                fprintf(stderr, "[huddump] %d nowhere: v0 %g %g %g\n", i, q[0], q[1], q[2]);
                for (int r = 0; r < 4; r++) fprintf(stderr, "[huddump]   W %g %g %g %g | V %g %g %g %g | P %g %g %g %g\n",
                    s->world[0][r*4], s->world[0][r*4+1], s->world[0][r*4+2], s->world[0][r*4+3], s->view[r*4], s->view[r*4+1], s->view[r*4+2], s->view[r*4+3],
                    p[r*4], p[r*4+1], p[r*4+2], p[r*4+3]);
            }
        }
        fprintf(stderr, "[huddump] %d type %d vp %d %d %d %d ortho %d n %u box %.0f %.0f %.0f %.0f z %d P %g %g %g %g %g %g tex %p\n", i, c->type,
                (int)s->vp.x, (int)s->vp.y, (int)s->vp.w, (int)s->vp.h, ortho, n, b[0], b[1], b[2], b[3], (int)s->rs[7],
                p[0], p[5], p[8], p[9], p[12], p[13], (void *)s->tex[0]);
    }
}
static int uf_find(int *p, int i) { while (p[i] != i) { p[i] = p[p[i]]; i = p[i]; } return i; }
static void hud_groups(Device *d, RFrame *f) {
    hud_dump(d, f);
    for (int i = 0; i < f->ncmd; i++) f->cmd[i].anchor = 0;
    if (!gl_hud_wide || scr_w * vir_h <= vir_w * scr_h) return;   // the screen is no wider than the game
    static int *idx, *par, cap; static float (*box)[4];
    if (f->ncmd > cap) { cap = f->ncmd * 2; idx = realloc(idx, cap * sizeof *idx); par = realloc(par, cap * sizeof *par); box = realloc(box, cap * sizeof *box); }
    int n = 0;
    for (int i = 0; i < f->ncmd; i++) if (hud_box(d, f, &f->cmd[i], box[n])) { idx[n] = i; par[n] = n; n++; }
    // Touching pieces join into windows, drawn in any order (a menu's title pill, frame and items are
    // drawn apart). Screen effects join nothing: a run of touching pieces, drawn over a 3D scene, that
    // tiles the whole screen (the flash when a dialogue advances; joining it pulled the status panel
    // into the middle for a moment).
    const float pad = 2.0f, W = (float)vir_w, H = (float)vir_h;
    static unsigned char *fx; static int fxcap;
    if (n > fxcap) { fxcap = n * 2; fx = realloc(fx, fxcap); }
    int first3d = -1;   // the first draw of a 3D scene
    for (int i = 0; i < f->ncmd && first3d < 0; i++) {
        const RCmd *c = &f->cmd[i]; const RState *st = &f->st[c->state];
        if (c->type <= RC_DRAW_IDX_UP && (st->vshader & FVF_POSMASK) != FVF_XYZRHW && is_screen(d, st->rt)) first3d = i;
    }
    int has3d = first3d >= 0;
    static int trace_frame;
    if (draw_trace_on() && !has3d && ++trace_frame % 60 == 0) {
        fprintf(stderr, "[drawtrace] 2D frame, %d pieces\n", n);
        for (int i = 0; i < n; i++)
            fprintf(stderr, "[drawtrace]   cmd %d box %.0f,%.0f-%.0f,%.0f from %08x %08x %08x %08x\n", idx[i], box[i][0], box[i][1], box[i][2], box[i][3],
                    f->cmd[idx[i]].ra[0], f->cmd[idx[i]].ra[1], f->cmd[idx[i]].ra[2], f->cmd[idx[i]].ra[3]);
    }
    // pieces showing a texture the game rendered into (a snapshot of the scene, drawn as tiles during
    // the dialogue flash in place of the 3D scene) are the scene, not windows
    #define SCENE_TEX(i) (f->st[f->cmd[idx[i]].state].tex[0] && ((f->st[f->cmd[idx[i]].state].tex[0]->usage & USAGE_RENDERTARGET) || f->st[f->cmd[idx[i]].state].tex[0]->screen_copy))
    #define ADDITIVE(i) (f->st[f->cmd[idx[i]].state].rs[27] && f->st[f->cmd[idx[i]].state].rs[20] == 2)   // ALPHABLENDENABLE, DESTBLEND ONE
    int snapshot = 0;
    for (int i = 0; i < n; i++) { fx[i] = SCENE_TEX(i); snapshot |= fx[i]; }
    // in such a frame, the glow drawn over the snapshot (additive sprites, many running off the screen)
    // is part of the effect too
    if (snapshot)
        for (int i = 0; i < n; i++)
            if (ADDITIVE(i) || box[i][0] < -4 || box[i][1] < -4 || box[i][2] > W + 4 || box[i][3] > H + 4) fx[i] = 1;
    #define TOUCH(i, j) (box[i][0] <= box[j][2] + pad && box[j][0] <= box[i][2] + pad && box[i][1] <= box[j][3] + pad && box[j][1] <= box[i][3] + pad)
    static float (*gb)[4]; static int gcap;
    if (n > gcap) { gcap = n * 2; gb = realloc(gb, gcap * sizeof *gb); }
    if (has3d) {   // runs of consecutive touching pieces that tile the whole screen
        for (int i = 0; i + 1 < n; i++)
            if (!fx[i] && !fx[i + 1] && TOUCH(i, i + 1)) { int a = uf_find(par, i), b = uf_find(par, i + 1); if (a != b) par[a] = b; }
        for (int i = 0; i < n; i++) { gb[i][0] = gb[i][1] = 1e30f; gb[i][2] = gb[i][3] = -1e30f; }
        for (int i = 0; i < n; i++) {
            float *g = gb[uf_find(par, i)];
            for (int k = 0; k < 2; k++) { if (box[i][k] < g[k]) g[k] = box[i][k]; if (box[i][k + 2] > g[k + 2]) g[k + 2] = box[i][k + 2]; }
        }
        for (int i = 0; i < n; i++)   // drawn over the scene (a backdrop drawn before it is not an effect)
            if (idx[i] > first3d) { float *g = gb[uf_find(par, i)]; if (g[0] <= 1 && g[2] >= W - 1 && g[1] <= 1 && g[3] >= H * 0.9f) fx[i] = 1; }
        for (int i = 0; i < n; i++) par[i] = i;
    }
    // Pieces meeting at an edge or corner join; overlapping pieces join when the overlap is at least a
    // quarter of the smaller one. A letter (no bigger than 16x16) joins anything bigger only when at
    // least half of it lies inside. (A speech bubble brushes the character name under the status
    // panel, or lies over the bottom strip of the panel's box, without belonging to it.)
    // Pieces that sat at a screen edge in the last frame, at the same place, keep to their window: a
    // new piece joins one only when at least half of it lies inside (numbers changing in the status
    // panel), so a speech bubble or an effect that merely touches the panel cannot pull it inward.
    static int (*prev)[5]; static int nprev, prevcap;
    static signed char *sa; static int sacap;
    if (n > sacap) { sacap = n * 2; sa = realloc(sa, sacap); }
    for (int i = 0; i < n; i++) {
        sa[i] = 0;
        int b0 = (int)lrintf(box[i][0]), b1 = (int)lrintf(box[i][1]), b2 = (int)lrintf(box[i][2]), b3 = (int)lrintf(box[i][3]);
        for (int k = 0; k < nprev; k++)
            if (prev[k][0] == b0 && prev[k][1] == b1 && prev[k][2] == b2 && prev[k][3] == b3) { sa[i] = (signed char)prev[k][4]; break; }
    }
    #define SMALL(i) (box[i][2] - box[i][0] <= 16 && box[i][3] - box[i][1] <= 16)
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++) {
            if (fx[i] || fx[j] || !TOUCH(i, j)) continue;
            float ox = fminf(box[i][2], box[j][2]) - fmaxf(box[i][0], box[j][0]);
            float oy = fminf(box[i][3], box[j][3]) - fmaxf(box[i][1], box[j][1]);
            float ai = (box[i][2] - box[i][0]) * (box[i][3] - box[i][1]), aj = (box[j][2] - box[j][0]) * (box[j][3] - box[j][1]);
            if (sa[i] != sa[j]) {
                if (sa[i] && sa[j]) continue;   // held to different edges
                float ao = sa[i] ? aj : ai;   // the newcomer must lie mostly inside
                if (ox <= 0 || oy <= 0 || ox * oy < 0.5f * ao) continue;
            } else if (SMALL(i) != SMALL(j)) {
                float area = SMALL(i) ? ai : aj;
                if (ox <= 0 || oy <= 0 || ox * oy < 0.5f * area) continue;
            } else if (ox > pad && oy > pad && ox * oy < 0.25f * fminf(ai, aj)) continue;   // a thin overlap (a
                // bubble over the bottom strip of the status panel's box); pieces meeting at an edge still join
            int a = uf_find(par, i), b = uf_find(par, j); if (a != b) par[a] = b;
        }
    #undef SMALL
    for (int i = 0; i < n; i++) { gb[i][0] = gb[i][1] = 1e30f; gb[i][2] = gb[i][3] = -1e30f; }
    for (int i = 0; i < n; i++) {
        float *g = gb[uf_find(par, i)];
        if (box[i][0] < g[0]) g[0] = box[i][0];
        if (box[i][2] > g[2]) g[2] = box[i][2];
    }
    #undef TOUCH
    #define REMEMBER_EDGE_PIECES() do { \
        if (n > prevcap) { prevcap = n * 2; prev = realloc(prev, prevcap * sizeof *prev); } \
        nprev = 0; \
        for (int i = 0; i < n; i++) if (f->cmd[idx[i]].anchor) { \
            prev[nprev][0] = (int)lrintf(box[i][0]); prev[nprev][1] = (int)lrintf(box[i][1]); \
            prev[nprev][2] = (int)lrintf(box[i][2]); prev[nprev][3] = (int)lrintf(box[i][3]); \
            prev[nprev][4] = f->cmd[idx[i]].anchor; nprev++; } } while (0)
    int left = 0;
    for (int i = 0; i < n; i++) {
        float *g = gb[uf_find(par, i)];
        f->cmd[idx[i]].anchor = fx[i] ? 0 : g[2] <= (float)vir_w * 0.45f ? -1 : g[0] >= (float)vir_w * 0.55f ? 1 : 0;
        left += f->cmd[idx[i]].anchor < 0;
    }
    REMEMBER_EDGE_PIECES();
    if (hud_dump_on() && d->frame % 300 == 0) {
        static unsigned last; if (d->frame != last) { last = d->frame;
        for (int i = 0; i < f->ncmd; i++) {
            const RCmd *c = &f->cmd[i]; const RState *st = &f->st[c->state];
            if (st->vp.x == 480 && st->vp.y == 64 || (c->type == RC_CLEAR && st->rt == d->backbuffer))
                fprintf(stderr, "[huddump] radar cmd %d type %d vlen %u flags %x anchor %d z %u zfunc %u vp %u %u %u %u\n", i, c->type, c->vlen, c->type == RC_CLEAR ? c->a[2] : 0,
                        c->anchor, st->rs[7], st->rs[23], st->vp.x, st->vp.y, st->vp.w, st->vp.h);
        } }
    }
    // PSO_HUD_DUMP: when the status panel (the piece at the top-left corner) leaves the left edge, list
    // the pieces of the window it joined (which draw pulled it into the middle).
    static int last_panel, logs;
    int tl = -1, panel = 0;
    for (int i = 0; i < n; i++) if (!fx[i] && box[i][0] < 120 && box[i][1] < 120 && box[i][2] > 150) { tl = i; break; }
    if (tl >= 0) panel = f->cmd[idx[tl]].anchor < 0 ? 1 : 2;
    if (hud_dump_on() && last_panel == 1 && panel == 2 && logs < 20) {
        logs++;
        int g = uf_find(par, tl);
        fprintf(stderr, "[hudjump] %d pieces, panel cmd %d box %.0f,%.0f-%.0f,%.0f, its window:\n", n, idx[tl], box[tl][0], box[tl][1], box[tl][2], box[tl][3]);
        for (int i = 0; i < n; i++) if (uf_find(par, i) == g)
            fprintf(stderr, "[hudjump]   cmd %d box %.0f,%.0f-%.0f,%.0f tex %s blend %u/%u%s\n", idx[i], box[i][0], box[i][1], box[i][2], box[i][3],
                    !f->st[f->cmd[idx[i]].state].tex[0] ? "none" : SCENE_TEX(i) ? "screen" : "file",
                    f->st[f->cmd[idx[i]].state].rs[19], f->st[f->cmd[idx[i]].state].rs[20], f->st[f->cmd[idx[i]].state].rs[27] ? "" : " off");
    }
    if (panel) last_panel = panel;
    (void)left;
}

static void st_fill(Device *d, RState *s) {
    memset(s, 0, sizeof *s);
    memcpy(s->rs, d->rs, sizeof s->rs); memcpy(s->tss, d->tss, sizeof s->tss);
    memcpy(s->view, d->transforms[2], 64); memcpy(s->proj, d->transforms[3], 64);
    memcpy(s->world, d->transforms[256], sizeof s->world); memcpy(s->texm, d->transforms[16], sizeof s->texm);
    s->vp = d->vp; s->mat = d->mat; memcpy(s->lights, d->lights, sizeof s->lights); memcpy(s->light_on, d->light_on, sizeof s->light_on);
    memcpy(s->clip, d->clip, sizeof s->clip); memcpy(s->tex, d->tex, sizeof s->tex);
    s->stream0 = d->stream[0]; s->stride0 = d->stream_stride[0]; s->indices = d->indices; s->base_vertex = d->base_vertex;
    s->vshader = d->vshader; s->pshader = d->pshader; s->rt = d->rt; s->ds = d->ds; s->cur_palette = d->cur_palette;
    s->tilt_dist = main_view_dist(s->view);
}
static void st_load(Device *d, const RState *s) {
    memcpy(d->rs, s->rs, sizeof s->rs); memcpy(d->tss, s->tss, sizeof s->tss);
    memcpy(d->transforms[2], s->view, 64); memcpy(d->transforms[3], s->proj, 64);
    memcpy(d->transforms[256], s->world, sizeof s->world); memcpy(d->transforms[16], s->texm, sizeof s->texm);
    d->vp = s->vp; d->mat = s->mat; memcpy(d->lights, s->lights, sizeof s->lights); memcpy(d->light_on, s->light_on, sizeof s->light_on);
    memcpy(d->clip, s->clip, sizeof s->clip); memcpy(d->tex, s->tex, sizeof s->tex);
    d->stream[0] = s->stream0; d->stream_stride[0] = s->stride0; d->indices = s->indices; d->base_vertex = s->base_vertex;
    d->vshader = s->vshader; d->pshader = s->pshader; d->rt = s->rt; d->ds = s->ds; d->cur_palette = s->cur_palette;
}

extern Cpu *draw_cpu;
static int draw_trace_on(void) { static int on = -1; if (on < 0) { const char *e = getenv("PSO_DRAW_TRACE"); on = e && atoi(e); } return on; }
static void draw_trace_stack(RCmd *c) {   // the first code addresses that follow a call instruction
    if (!draw_trace_on() || !draw_cpu) return;
    Cpu *cpu = draw_cpu; uint32_t sp = rd32(cpu->r + ESP); int k = 0;
    for (uint32_t o = 0; o < 1024 && k < 4; o += 4) {
        uint32_t v = LD32(sp + o);
        if (v < 0x401006 || v >= 0x8EC000) continue;
        if (G[v - 5] == 0xE8 || (G[v - 6] == 0xFF && (G[v - 5] & 0x38) == 0x10) || (G[v - 2] == 0xFF && (G[v - 1] & 0x38) == 0x10) || (G[v - 3] == 0xFF && (G[v - 2] & 0x38) == 0x10))
            c->ra[k++] = v;
    }
}
static RCmd *rec_cmd(Device *d, int type) {
    RFrame *f = &rf[rcur];
    if (f->nst == f->capst) { f->capst = f->capst ? f->capst * 2 : 256; f->st = realloc(f->st, (size_t)f->capst * sizeof *f->st); }
    st_fill(d, &f->st[f->nst]);
    uint32_t si = (uint32_t)f->nst;
    if (f->nst && !memcmp(&f->st[f->nst - 1], &f->st[f->nst], sizeof(RState))) si = (uint32_t)(f->nst - 1); else f->nst++;
    if (f->ncmd == f->capcmd) { f->capcmd = f->capcmd ? f->capcmd * 2 : 1024; f->cmd = realloc(f->cmd, (size_t)f->capcmd * sizeof *f->cmd); }
    RCmd *c = &f->cmd[f->ncmd++];
    memset(c, 0, sizeof *c);
    c->type = (uint8_t)type; c->state = si; c->match = -1;
    draw_trace_stack(c);
    return c;
}
static size_t rec_data(const void *p, size_t n) {
    RFrame *f = &rf[rcur];
    size_t at = (f->ndata + 15) & ~(size_t)15;
    if (at + n > f->capdata) { while (at + n > f->capdata) f->capdata = f->capdata ? f->capdata * 2 : (1u << 20); f->data = realloc(f->data, f->capdata); }
    memcpy(f->data + at, p, n); f->ndata = at + n;
    return at;
}

// ---- blending
static void lerp_mat(float *o, const float *a, const float *b, float t) {   // a = previous, b = current
    for (int i = 0; i < 16; i++) o[i] = a[i] + (b[i] - a[i]) * t;
    for (int r = 0; r < 3; r++) {   // keep each basis row's length (no shrinking while turning)
        float la = sqrtf(a[r*4]*a[r*4] + a[r*4+1]*a[r*4+1] + a[r*4+2]*a[r*4+2]);
        float lb = sqrtf(b[r*4]*b[r*4] + b[r*4+1]*b[r*4+1] + b[r*4+2]*b[r*4+2]);
        float lo = sqrtf(o[r*4]*o[r*4] + o[r*4+1]*o[r*4+1] + o[r*4+2]*o[r*4+2]);
        if (lo > 1e-6f) { float k = (la + (lb - la) * t) / lo; o[r*4] *= k; o[r*4+1] *= k; o[r*4+2] *= k; }
    }
}
// The last column (projective part) must not change for a blend to make sense. It is compared with
// a tolerance: the game's animation maths leaves rounding noise there from tick to tick (exact
// comparison stopped the player character's animated parts from blending: they moved at 30 Hz).
static int w_same(const float *a, const float *b) {
    for (int i = 3; i < 16; i += 4) if (!(fabsf(a[i] - b[i]) <= 1e-3f * (1.0f + fabsf(b[i])))) return 0;
    return 1;
}
static int mat_close(const float *a, const float *b, float move) {   // small enough a change to blend?
    if (!memcmp(a, b, 64)) return 0;   // nothing to do
    for (int r = 0; r < 3; r++) {
        float la = sqrtf(a[r*4]*a[r*4] + a[r*4+1]*a[r*4+1] + a[r*4+2]*a[r*4+2]);
        float lb = sqrtf(b[r*4]*b[r*4] + b[r*4+1]*b[r*4+1] + b[r*4+2]*b[r*4+2]);
        if (la < 1e-6f || lb < 1e-6f) return 0;
        float dot = (a[r*4]*b[r*4] + a[r*4+1]*b[r*4+1] + a[r*4+2]*b[r*4+2]) / (la * lb);
        if (dot < 0.5f || fabsf(la - lb) > 0.5f * la) return 0;   // turned more than 60 degrees, or rescaled: a cut
    }
    float dx = a[12] - b[12], dy = a[13] - b[13], dz = a[14] - b[14];
    return dx*dx + dy*dy + dz*dz < move * move && w_same(a, b);
}
// View matrices: blend where the camera is and which way it faces, not the raw numbers (the
// translation row is the world origin seen from the camera, which swings a long way when it turns).
static void view_eye(const float *v, float *e) {   // eye = -t * R^T
    for (int j = 0; j < 3; j++) e[j] = -(v[12] * v[j * 4] + v[13] * v[j * 4 + 1] + v[14] * v[j * 4 + 2]);
}
static int view_close(const float *a, const float *b) {
    if (!memcmp(a, b, 64)) return 0;
    float ea[3], eb[3]; view_eye(a, ea); view_eye(b, eb);
    float dx = ea[0] - eb[0], dy = ea[1] - eb[1], dz = ea[2] - eb[2];
    if (!(dx*dx + dy*dy + dz*dz < 400.0f * 400.0f)) return 0;
    for (int col = 0; col < 3; col++) {   // camera axes are the columns of R
        float dot = a[col] * b[col] + a[4 + col] * b[4 + col] + a[8 + col] * b[8 + col];
        if (dot < 0.5f) return 0;
    }
    return w_same(a, b);
}
static void lerp_view(float *o, const float *a, const float *b, float t) {
    float ea[3], eb[3], e[3]; view_eye(a, ea); view_eye(b, eb);
    for (int j = 0; j < 3; j++) e[j] = ea[j] + (eb[j] - ea[j]) * t;
    for (int i = 0; i < 16; i++) o[i] = a[i] + (b[i] - a[i]) * t;
    // re-orthonormalise the camera axes (columns): normalise x and z, y = z cross x
    float *m = o;
    float x[3] = {m[0], m[4], m[8]}, z[3] = {m[2], m[6], m[10]};
    float lx = sqrtf(x[0]*x[0] + x[1]*x[1] + x[2]*x[2]), lz = sqrtf(z[0]*z[0] + z[1]*z[1] + z[2]*z[2]);
    if (lx < 1e-6f || lz < 1e-6f) { memcpy(o, b, 64); return; }
    for (int j = 0; j < 3; j++) { x[j] /= lx; z[j] /= lz; }
    float dxz = x[0]*z[0] + x[1]*z[1] + x[2]*z[2];
    for (int j = 0; j < 3; j++) x[j] -= dxz * z[j];
    lx = sqrtf(x[0]*x[0] + x[1]*x[1] + x[2]*x[2]); for (int j = 0; j < 3; j++) x[j] /= lx;
    float y[3] = {z[1]*x[2] - z[2]*x[1], z[2]*x[0] - z[0]*x[2], z[0]*x[1] - z[1]*x[0]};
    float ya[3] = {b[1], b[5], b[9]};   // keep the game's handedness
    if (y[0]*ya[0] + y[1]*ya[1] + y[2]*ya[2] < 0) for (int j = 0; j < 3; j++) y[j] = -y[j];
    for (int r = 0; r < 3; r++) { m[r*4] = x[r]; m[r*4+1] = y[r]; m[r*4+2] = z[r]; }
    for (int j = 0; j < 3; j++) m[12 + j] = -(e[0] * m[j] + e[1] * m[4 + j] + e[2] * m[8 + j]);   // t = -e * R
}
static uint64_t mix64(uint64_t h, uint64_t v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); return h * 0xff51afd7ed558ccdull; }
static uint64_t cmd_base_key(const RFrame *f, const RCmd *c) {
    const RState *s = &f->st[c->state];
    uint64_t h = mix64(c->type, (uint64_t)(uintptr_t)s->rt);
    for (int i = 0; i < 5; i++) h = mix64(h, c->a[i]);
    h = mix64(h, c->vlen); h = mix64(h, c->ilen);
    h = mix64(h, s->vshader); h = mix64(h, (uintptr_t)s->tex[0]);
    if (c->type == RC_DRAW || c->type == RC_DRAW_IDX) { h = mix64(h, (uintptr_t)s->stream0); h = mix64(h, (uintptr_t)s->indices); h = mix64(h, s->base_vertex); }
    return h ? h : 1;
}
#define KT_BITS 15
static uint64_t kt_key[1 << KT_BITS]; static int kt_val[1 << KT_BITS];
static void kt_clear(void) { memset(kt_key, 0, sizeof kt_key); }
static int *kt_slot(uint64_t k, int add) {
    uint32_t i = (uint32_t)(k >> 20) & ((1u << KT_BITS) - 1);
    for (int n = 0; n < (1 << KT_BITS); n++, i = (i + 1) & ((1u << KT_BITS) - 1)) {
        if (kt_key[i] == k) return &kt_val[i];
        if (!kt_key[i]) { if (!add) return NULL; kt_key[i] = k; kt_val[i] = 0; return &kt_val[i]; }
    }
    return NULL;
}
static void key_frame(RFrame *f) {   // full key = base key + how many draws like it came before
    kt_clear();
    for (int i = 0; i < f->ncmd; i++) {
        uint64_t b = cmd_base_key(f, &f->cmd[i]);
        int *n = kt_slot(b, 1);
        f->cmd[i].key = mix64(b, n ? (uint64_t)(*n)++ : (uint64_t)i);
        if (!f->cmd[i].key) f->cmd[i].key = 1;
    }
}
static void match_frames(RFrame *cur, RFrame *prev) {
    key_frame(prev); key_frame(cur);
    kt_clear();
    for (int i = 0; i < prev->ncmd; i++) { int *v = kt_slot(prev->cmd[i].key, 1); if (v) *v = i; }
    for (int i = 0; i < cur->ncmd; i++) { int *v = kt_slot(cur->cmd[i].key, 0); cur->cmd[i].match = v ? *v : -1; }
}
// Blend vertex positions of a user-memory draw; NULL if the vertices can't be blended.
static const uint8_t *blend_verts(const RFrame *cur, const RCmd *c, const RFrame *prev, const RCmd *p, float t, int rhw) {
    static uint8_t *buf; static size_t cap;
    uint32_t stride = c->type == RC_DRAW_UP ? c->a[3] : c->a[5];
    uint32_t pstride = p->type == RC_DRAW_UP ? p->a[3] : p->a[5];
    if (stride < 12 || stride != pstride || c->vlen != p->vlen || !c->vlen) return NULL;
    const uint8_t *a = prev->data + p->voff, *b = cur->data + c->voff;
    if (!memcmp(a, b, c->vlen)) return NULL;
    size_t n = c->vlen / stride;
    float lim = rhw ? 48.0f : 150.0f, lim2 = lim * lim;
    for (size_t i = 0; i < n; i++) {
        float pa[3], pb[3]; memcpy(pa, a + i * stride, 12); memcpy(pb, b + i * stride, 12);
        float dx = pa[0] - pb[0], dy = pa[1] - pb[1], dz = rhw ? 0 : pa[2] - pb[2];
        if (!(dx*dx + dy*dy + dz*dz < lim2)) return NULL;
    }
    // 2D: only the same sprite moving blends. A letter paired with a different letter (text appearing
    // or changing) or a sprite changing colour or image is drawn as it is, not slid between the two.
    if (rhw)
        for (size_t i = 0; i < n; i++)
            if (memcmp(a + i * stride + 16, b + i * stride + 16, stride - 16)) return NULL;
    // Letters are not blended at all: every copy of a letter is the same sprite, so when text appears
    // or a page changes, one "e" gets paired with another "e" nearby and the in-between frame shows
    // text sliding or doubled. Text keeps the game's own 30 per second.
    if (rhw) {
        float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        for (size_t i = 0; i < n; i++) {
            float pb[2]; memcpy(pb, b + i * stride, 8);
            x0 = fminf(x0, pb[0]); x1 = fmaxf(x1, pb[0]); y0 = fminf(y0, pb[1]); y1 = fmaxf(y1, pb[1]);
        }
        if (x1 - x0 <= 24.0f && y1 - y0 <= 24.0f) return NULL;   // in the game's 640x480 units
    }
    if (c->vlen > cap) { cap = c->vlen * 2; buf = realloc(buf, cap); }
    memcpy(buf, b, c->vlen);
    for (size_t i = 0; i < n; i++) {
        float pa[3], pb[3], o[3]; memcpy(pa, a + i * stride, 12); memcpy(pb, b + i * stride, 12);
        for (int k = 0; k < 3; k++) o[k] = pa[k] + (pb[k] - pa[k]) * t;
        memcpy(buf + i * stride, o, 12);
    }
    return buf;
}

static void replay(Device *d, RFrame *f, RFrame *prev, float t) {
    RState live; st_fill(d, &live);
    replay_t = t;
    for (int i = 0; i < f->ncmd; i++) {
        RCmd *c = &f->cmd[i];
        const RState *s = &f->st[c->state];
        st_load(d, s);
        const RCmd *p = prev && c->match >= 0 ? &prev->cmd[c->match] : NULL;
        const RState *ps = p ? &prev->st[p->state] : NULL;
        int rhw = (s->vshader & FVF_POSMASK) == FVF_XYZRHW;
        tilt_fixed = 1; tilt_dist = s->tilt_dist;
        if (prev) { ist_cmds++; if (p) ist_match++; }
        if (p && !rhw && memcmp(ps->view, s->view, 64)) { if (view_close(ps->view, s->view)) ist_vblend++; else ist_vcut++; }
        if (p && !rhw) {
            if (view_close(ps->view, s->view)) { lerp_view(d->transforms[2], ps->view, s->view, t); }
            for (int w = 0; w < 4; w++)
                if (mat_close(ps->world[w], s->world[w], 400)) lerp_mat(d->transforms[256 + w], ps->world[w], s->world[w], t);
        }
        const uint8_t *vd = f->data + c->voff;
        if (p && (c->type == RC_DRAW_UP || c->type == RC_DRAW_IDX_UP) && p->type == c->type) {
            const uint8_t *bv = blend_verts(f, c, prev, p, t, rhw);
            if (bv) vd = bv;
        }
        cur_anchor = c->anchor;
        switch (c->type) {
        case RC_DRAW: x_draw(d, c->a[0], c->a[1], c->a[2]); break;
        case RC_DRAW_IDX: x_draw_indexed(d, c->a[0], c->a[1], c->a[2], c->a[3], c->a[4]); break;
        case RC_DRAW_UP: x_draw_up(d, c->a[0], c->a[1], vd, c->a[3]); break;
        case RC_DRAW_IDX_UP: x_draw_indexed_up(d, c->a[0], c->a[1], c->a[2], c->a[3], f->data + c->ioff, c->a[4], vd, c->a[5]); break;
        case RC_CLEAR: x_clear(d, c->a[0], c->vlen ? (const int32_t *)(f->data + c->voff) : NULL, c->a[2], c->a[3], c->z, c->a[4]); break;
        }
    }
    tilt_fixed = 0; replay_t = 1; cur_anchor = 0;
    st_load(d, &live);
}
static void interp_flush(Device *d) {   // draw what was recorded now; the rest of this tick draws directly
    RFrame *f = &rf[rcur];
    if (!rec_active()) return;
    if (hud_dump_on() && d->frame % 300 < 2) { static int n; static unsigned fr; if (d->frame / 300 != fr) { fr = d->frame / 300; n = 0; } if (n++ < 6) fprintf(stderr, "[huddump] early flush at draw %d, frame %u\n", f->ncmd, d->frame); }
    hud_groups(d, f);
    replay(d, f, NULL, 1);
    f->immediate = 1;
}
// A resource or surface is going away: no recorded draw may use it afterwards.
void gl_interp_forget(void *p) {
    if (!g_dev || !p) return;
    for (int k = 0; k < 2; k++) {
        RFrame *f = &rf[k];
        int used = 0;
        for (int i = 0; i < f->nst && !used; i++) {
            const RState *s = &f->st[i];
            if (s->stream0 == p || s->indices == p || (void *)s->rt == p || (void *)s->ds == p) used = 1;
            for (int t = 0; t < 8; t++) if (s->tex[t] == p) used = 1;
            if (s->rt && s->rt->own == p) used = 1;
        }
        if (!used) continue;
        if (k == rcur && on_gl_thread() && rec_active()) interp_flush(g_dev);
        if (k != rcur) f->valid = 0;
        f->nst = 0; f->ncmd = 0; f->ndata = 0;   // its draws are done (or no longer needed)
    }
}
void gl_interp_reset(void) { for (int k = 0; k < 2; k++) { rf[k].ncmd = rf[k].nst = 0; rf[k].ndata = 0; rf[k].valid = 0; rf[k].immediate = 0; } }

// ---- the back end's entry points
void gl_draw(Device *d, uint32_t prim, uint32_t start, uint32_t count) {
    if (!on_gl_thread()) return;
    if (!rec_active()) { x_draw(d, prim, start, count); return; }
    RCmd *c = rec_cmd(d, RC_DRAW); c->a[0] = prim; c->a[1] = start; c->a[2] = count;
}
void gl_draw_indexed(Device *d, uint32_t prim, uint32_t min_index, uint32_t num_vertices, uint32_t start_index, uint32_t count) {
    if (!on_gl_thread()) return;
    if (!rec_active()) { x_draw_indexed(d, prim, min_index, num_vertices, start_index, count); return; }
    RCmd *c = rec_cmd(d, RC_DRAW_IDX); c->a[0] = prim; c->a[1] = min_index; c->a[2] = num_vertices; c->a[3] = start_index; c->a[4] = count;
}
void gl_draw_up(Device *d, uint32_t prim, uint32_t count, uint32_t data, uint32_t stride) {
    if (on_gl_thread() && count) {
        if (!rec_active()) x_draw_up(d, prim, count, G + data, stride);
        else {
            size_t n = (size_t)prim_verts(prim, count) * stride;
            RCmd *c = rec_cmd(d, RC_DRAW_UP); c->a[0] = prim; c->a[1] = count; c->a[3] = stride;
            c->voff = rec_data(G + data, n); c->vlen = n;
        }
    }
    d->stream[0] = NULL; d->stream_stride[0] = 0;   // D3D8 resets stream 0 after *UP draws
}
void gl_draw_indexed_up(Device *d, uint32_t prim, uint32_t min_index, uint32_t num_vertices, uint32_t count,
                        uint32_t idata, uint32_t ifmt, uint32_t vdata, uint32_t stride) {
    if (on_gl_thread() && count) {
        if (!rec_active()) x_draw_indexed_up(d, prim, min_index, num_vertices, count, G + idata, ifmt, G + vdata, stride);
        else {
            GLsizei n; gl_prim(prim, count, &n);
            size_t vn = (size_t)(min_index + num_vertices) * stride, in = (size_t)n * (ifmt == FMT_INDEX32 ? 4 : 2);
            RCmd *c = rec_cmd(d, RC_DRAW_IDX_UP); c->a[0] = prim; c->a[1] = min_index; c->a[2] = num_vertices; c->a[3] = count; c->a[4] = ifmt; c->a[5] = stride;
            c->voff = rec_data(G + vdata, vn); c->vlen = vn; c->ioff = rec_data(G + idata, in); c->ilen = in;
        }
    }
    d->stream[0] = NULL; d->indices = NULL;
}
void gl_clear(Device *d, uint32_t count, uint32_t rects, uint32_t flags, uint32_t color, float z, uint32_t stencil) {
    if (!on_gl_thread()) return;
    int32_t tmp[4 * 64];
    uint32_t n = count && rects ? (count > 64 ? 64 : count) : 0;
    for (uint32_t i = 0; i < 4 * n; i++) tmp[i] = (int32_t)LD32(rects + 4 * i);
    if (!rec_active()) { x_clear(d, n, n ? tmp : NULL, flags, color, z, stencil); return; }
    RCmd *c = rec_cmd(d, RC_CLEAR); c->a[0] = n; c->a[2] = flags; c->a[3] = color; c->a[4] = stencil; c->z = z;
    if (n) { c->voff = rec_data(tmp, 16 * n); c->vlen = 16 * n; }
}
void gl_present(Device *d) {
    if (!on_gl_thread()) return;
    RFrame *f = &rf[rcur], *prev = &rf[rcur ^ 1];
    int k = interp_frames();
    if ((k > 1 || gl_hud_wide) && !f->immediate) {
        hud_groups(d, f);
        if (k > 1 && prev->valid && f->ncmd) {
            match_frames(f, prev);
            for (int i = 1; i < k; i++) { replay(d, f, prev, (float)i / (float)k); x_present(d); }
        }
        replay(d, f, NULL, 1);
        x_present(d);
        f->valid = 1;
    } else {
        x_present(d);
        f->valid = 0;
    }
    rcur ^= 1;
    if (gl_interp_want && gl_interp_want != interp_k) {
        interp_k = gl_interp_want < 1 ? 1 : gl_interp_want > 8 ? 8 : gl_interp_want;
        rf[0].valid = rf[1].valid = 0;
        fprintf(stderr, "[gl] now %d frames shown per game tick\n", interp_k);
    }
    RFrame *n = &rf[rcur];
    n->ncmd = n->nst = 0; n->ndata = 0; n->immediate = 0; n->valid = 0;
}
