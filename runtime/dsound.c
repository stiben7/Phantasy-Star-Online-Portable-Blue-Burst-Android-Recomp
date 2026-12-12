// DirectSound (with DirectSound3D) mixed in software and played through AAudio.
// Buffers live in guest memory (Lock hands out pointers into them); a mixer thread (the AAudio data
// callback, or a timer thread if no audio device opens) resamples every playing buffer to 48 kHz
// stereo, applies volume/pan/frequency and 3D attenuation, and advances the play cursors that the
// game reads back with GetCurrentPosition.
#include "com.h"
#include <aaudio/AAudio.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

void set_event(uint32_t h, int v);
#define RET(v) do { W32(EAX, (v)); return; } while (0)
#define DS_OK 0u
#define DSERR_INVALIDPARAM 0x80070057u
#define DSERR_NOINTERFACE E_NOINTERFACE
enum { OUT_RATE = 48000, MAXBUF = 512 };

typedef struct { float x, y, z; } V3;
typedef struct Buf {
    int used, primary, refs, is3d;
    uint32_t mem, size;            // guest memory, bytes
    uint32_t data_owner;           // index of the buffer that owns mem (duplicates share)
    int rate, ch, bits, align;     // format
    int freq;                      // 0 = format rate
    int vol, pan;                  // hundredths of dB, -10000..10000
    int playing, looping;
    double pos;                    // play position in frames
    uint32_t notify_n, notify_off[32], notify_ev[32];
    V3 p, v; float mind, maxd; int mode;   // 3D
    uint32_t obj, obj3d, objnotify;
} Buf;
static Buf bufs[MAXBUF];
static struct { V3 p, front, top; float dist, rolloff; } lis = {{0, 0, 0}, {0, 0, 1}, {0, 1, 0}, 1, 1};
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static float master = 1.0f;

static float db_gain(int v) { return v <= -10000 ? 0.0f : powf(10.0f, (float)v / 2000.0f); }
static float sample(const Buf *b, uint32_t frame, int chn) {
    uint32_t off = frame * (uint32_t)b->align + (uint32_t)(chn < b->ch ? chn : 0) * (uint32_t)(b->bits / 8);
    if (off + (uint32_t)(b->bits / 8) > b->size) return 0;
    if (b->bits == 16) return (float)(int16_t)LD16(b->mem + off) / 32768.0f;
    return ((float)*(uint8_t *)(G + b->mem + off) - 128.0f) / 128.0f;
}
static void gains3d(const Buf *b, float *l, float *r) {
    if (!b->is3d || b->mode == 2) { *l = *r = 1; return; }   // DS3DMODE_DISABLE
    V3 d = b->p;
    if (b->mode != 1) { d.x -= lis.p.x; d.y -= lis.p.y; d.z -= lis.p.z; }   // not HEADRELATIVE
    float dist = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
    float mind = b->mind > 0 ? b->mind : 1, maxd = b->maxd > mind ? b->maxd : 1e9f;
    float dd = dist < mind ? mind : dist > maxd ? maxd : dist;
    float g = mind / (mind + lis.rolloff * (dd - mind));
    float px = 0;
    if (dist > 1e-4f) {
        V3 f = lis.front, t = lis.top;
        V3 right = {t.y * f.z - t.z * f.y, t.z * f.x - t.x * f.z, t.x * f.y - t.y * f.x};   // top x front (left-handed)
        float rl = sqrtf(right.x * right.x + right.y * right.y + right.z * right.z);
        if (b->mode == 1) px = d.x / dist;
        else if (rl > 1e-6f) px = (d.x * right.x + d.y * right.y + d.z * right.z) / (dist * rl);
    }
    *l = g * (px > 0 ? 1 - 0.7f * px : 1);
    *r = g * (px < 0 ? 1 + 0.7f * px : 1);
}
static void mix(float *out, int frames) {   // interleaved stereo
    memset(out, 0, sizeof(float) * 2 * (size_t)frames);
    pthread_mutex_lock(&lock);
    for (int i = 0; i < MAXBUF; i++) {
        Buf *b = &bufs[i];
        if (!b->used || b->primary || !b->playing || !b->align || !b->size) continue;
        uint32_t nframes = b->size / (uint32_t)b->align;
        if (!nframes) continue;
        double step = (double)(b->freq ? b->freq : b->rate) / OUT_RATE;
        float g = db_gain(b->vol) * master, gl = g, gr = g, al, ar;
        if (b->pan > 0) gl *= db_gain(-b->pan); else if (b->pan < 0) gr *= db_gain(b->pan);
        gains3d(b, &al, &ar); gl *= al; gr *= ar;
        double pos = b->pos;
        for (int f = 0; f < frames; f++) {
            uint32_t i0 = (uint32_t)pos, i1 = i0 + 1 < nframes ? i0 + 1 : (b->looping ? 0 : i0);
            float t = (float)(pos - i0);
            float sl = sample(b, i0, 0) * (1 - t) + sample(b, i1, 0) * t;
            float sr = b->ch > 1 ? sample(b, i0, 1) * (1 - t) + sample(b, i1, 1) * t : sl;
            out[2 * f] += sl * gl; out[2 * f + 1] += sr * gr;
            double np = pos + step;
            // notifications crossed in this step
            for (uint32_t k = 0; k < b->notify_n; k++) {
                uint32_t nf = b->notify_off[k] / (uint32_t)b->align;
                if (b->notify_off[k] != 0xFFFFFFFFu && pos < nf + 1 && np >= nf + 1) set_event(b->notify_ev[k], 1);
            }
            pos = np;
            if (pos >= nframes) {
                if (b->looping) pos -= nframes;
                else {
                    b->playing = 0; pos = 0;
                    for (uint32_t k = 0; k < b->notify_n; k++) if (b->notify_off[k] == 0xFFFFFFFFu) set_event(b->notify_ev[k], 1);
                    break;
                }
            }
        }
        b->pos = pos;
    }
    pthread_mutex_unlock(&lock);
}

// ---- output -----------------------------------------------------------------------------------
static AAudioStream *stream;
static float peak;
static int total, meter_logs, dumped;
static FILE *dump;   // DSOUND_DUMP=path: first 30 s of output as raw s16le stereo 48 kHz
// Set while the app is in the background: the mixer keeps running (so the game's play cursors keep
// moving as on a PC that lost focus) but nothing is heard.
volatile int dsound_muted;
static aaudio_data_callback_result_t on_audio(AAudioStream *s, void *user, void *data, int32_t frames) {
    float tmp[2 * 4096];
    int16_t *o = data;
    int32_t all = frames;
    while (frames > 0) {
        int n = frames > 4096 ? 4096 : frames;
        mix(tmp, n);
        for (int i = 0; i < 2 * n; i++) {
            float v = tmp[i]; v = v > 1 ? 1 : v < -1 ? -1 : v; *o++ = (int16_t)(v * 32767.0f);
            if (fabsf(v) > peak) peak = fabsf(v);
        }
        frames -= n; total += n;
    }
    if (dsound_muted) memset(data, 0, (size_t)all * 2 * sizeof(int16_t));
    if (dump && dumped < OUT_RATE * 2 * 30) { size_t k = (size_t)(o - (int16_t *)data); fwrite(data, 2, k, dump); dumped += (int)k; if (dumped >= OUT_RATE * 2 * 30) { fclose(dump); dump = NULL; } }
    if (total >= OUT_RATE * 5) {   // level log every 5 s
        int playing = 0;
        for (int i = 0; i < MAXBUF; i++) playing += bufs[i].used && bufs[i].playing && !bufs[i].primary;
        if (meter_logs++ < 24) fprintf(stderr, "[dsound] peak %.3f, %d buffers playing\n", peak, playing);
        total = 0; peak = 0;
    }
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}
static void *timer_thread(void *arg) {   // no audio device: keep cursors moving at real time
    float tmp[2 * 480];
    for (;;) { mix(tmp, 480); usleep(10000); }
    return NULL;
}
static void audio_start(void) {
    static int started;
    if (started++) return;
    if (getenv("DSOUND_DUMP")) dump = fopen(getenv("DSOUND_DUMP"), "wb");
    const char *m = getenv("PSO_VOLUME");
    if (m) master = (float)atof(m);
    AAudioStreamBuilder *bld;
    if (AAudio_createStreamBuilder(&bld) == AAUDIO_OK) {
        AAudioStreamBuilder_setSampleRate(bld, OUT_RATE);
        AAudioStreamBuilder_setChannelCount(bld, 2);
        AAudioStreamBuilder_setFormat(bld, AAUDIO_FORMAT_PCM_I16);
        AAudioStreamBuilder_setPerformanceMode(bld, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
        AAudioStreamBuilder_setUsage(bld, AAUDIO_USAGE_GAME);
        AAudioStreamBuilder_setContentType(bld, AAUDIO_CONTENT_TYPE_SONIFICATION);
        AAudioStreamBuilder_setDataCallback(bld, on_audio, NULL);
        aaudio_result_t r = AAudioStreamBuilder_openStream(bld, &stream);
        AAudioStreamBuilder_delete(bld);
        if (r == AAUDIO_OK && AAudioStream_requestStart(stream) == AAUDIO_OK) {
            fprintf(stderr, "[dsound] AAudio %d Hz, burst %d frames\n", AAudioStream_getSampleRate(stream), AAudioStream_getFramesPerBurst(stream));
            return;
        }
        fprintf(stderr, "[dsound] AAudio failed (%s): silent timer mixer\n", AAudio_convertResultToText(r));
        if (stream) { AAudioStream_close(stream); stream = NULL; }
    }
    pthread_t t; pthread_create(&t, NULL, timer_thread, NULL); pthread_detach(t);
}

// ---- IDirectSoundBuffer -----------------------------------------------------------------------
#define BUF Buf *b = com_host(ARG(0)); if (!b) RET(DSERR_INVALIDPARAM)
static ComClass cls_buf, cls_3d, cls_notify;
static uint32_t pos_bytes(const Buf *b) { return b->align ? ((uint32_t)b->pos * (uint32_t)b->align) % (b->size ? b->size : 1) : 0; }

static void b_QueryInterface(Cpu *c) {
    BUF;
    uint32_t g = LD32(ARG(1)), out = ARG(2);
    pthread_mutex_lock(&lock);
    uint32_t r = 0;
    if (g == 0x279AFA85u || g == 0x6825A449u || g == 0) r = b->obj;
    else if (g == 0x279AFA86u) { if (!b->obj3d) b->obj3d = com_new(&cls_3d, b); r = b->obj3d; }
    else if (g == 0x279AFA84u && b->primary) { static uint32_t lobj; extern ComClass cls_listener; if (!lobj) lobj = com_new(&cls_listener, b); r = lobj; }
    else if (g == 0xB0210783u) { if (!b->objnotify) b->objnotify = com_new(&cls_notify, b); r = b->objnotify; }
    pthread_mutex_unlock(&lock);
    if (!r) fprintf(stderr, "[dsound] buffer QueryInterface %08x: no interface\n", g);
    ST32(out, r);
    RET(r ? DS_OK : DSERR_NOINTERFACE);
}
static void b_AddRef(Cpu *c) { BUF; RET((uint32_t)++b->refs); }
static void b_Release(Cpu *c) {
    BUF;
    pthread_mutex_lock(&lock);
    int r = --b->refs;
    if (r <= 0 && !b->primary) {
        b->used = 0; b->playing = 0;
        int shared = 0;
        for (int i = 0; i < MAXBUF; i++) if (bufs[i].used && bufs[i].mem == b->mem) shared = 1;
        if (!shared && b->mem) guest_free(b->mem);
    }
    pthread_mutex_unlock(&lock);
    RET(r > 0 ? (uint32_t)r : 0);
}
static void b_GetCaps(Cpu *c) {
    BUF; uint32_t p = ARG(1);
    ST32(p + 4, b->primary ? 0x11 : 0xE0); ST32(p + 8, b->size); ST32(p + 12, 0); ST32(p + 16, 0);
    RET(DS_OK);
}
static void b_GetCurrentPosition(Cpu *c) {
    BUF;
    pthread_mutex_lock(&lock);
    uint32_t play = pos_bytes(b), write = b->size ? (play + (uint32_t)(b->rate / 100) * (uint32_t)b->align) % b->size : 0;
    pthread_mutex_unlock(&lock);
    if (ARG(1)) ST32(ARG(1), play);
    if (ARG(2)) ST32(ARG(2), write);
    RET(DS_OK);
}
static void b_GetFormat(Cpu *c) {
    BUF; uint32_t p = ARG(1);
    if (p && ARG(2) >= 16) {
        ST16(p, 1); ST16(p + 2, (uint16_t)b->ch); ST32(p + 4, (uint32_t)b->rate); ST32(p + 8, (uint32_t)(b->rate * b->align));
        ST16(p + 12, (uint16_t)b->align); ST16(p + 14, (uint16_t)b->bits);
        if (ARG(2) >= 18) ST16(p + 16, 0);
    }
    if (ARG(3)) ST32(ARG(3), 18);
    RET(DS_OK);
}
static void b_GetVolume(Cpu *c) { BUF; ST32(ARG(1), (uint32_t)b->vol); RET(DS_OK); }
static void b_GetPan(Cpu *c) { BUF; ST32(ARG(1), (uint32_t)b->pan); RET(DS_OK); }
static void b_GetFrequency(Cpu *c) { BUF; ST32(ARG(1), (uint32_t)(b->freq ? b->freq : b->rate)); RET(DS_OK); }
static void b_GetStatus(Cpu *c) { BUF; ST32(ARG(1), b->primary ? 1u : (uint32_t)(b->playing ? 1 | (b->looping ? 4 : 0) : 0)); RET(DS_OK); }
static void b_Initialize(Cpu *c) { RET(DS_OK); }
static void b_Lock(Cpu *c) {   // (off, bytes, *p1, *n1, *p2, *n2, flags)
    BUF;
    uint32_t off = ARG(1), n = ARG(2), fl = ARG(7);
    if (b->primary || !b->size) RET(DSERR_INVALIDPARAM);
    if (fl & 1) off = (pos_bytes(b) + (uint32_t)(b->rate / 100) * (uint32_t)b->align) % b->size;   // FROMWRITECURSOR
    if (fl & 2) n = b->size;   // ENTIREBUFFER
    off %= b->size;
    if (n > b->size) n = b->size;
    uint32_t n1 = off + n > b->size ? b->size - off : n;
    ST32(ARG(3), b->mem + off); ST32(ARG(4), n1);
    if (ARG(5)) ST32(ARG(5), n1 < n ? b->mem : 0);
    if (ARG(6)) ST32(ARG(6), n - n1);
    RET(DS_OK);
}
static void b_Play(Cpu *c) { BUF; pthread_mutex_lock(&lock); b->playing = 1; b->looping = (ARG(3) & 1) != 0; pthread_mutex_unlock(&lock); RET(DS_OK); }
static void b_SetCurrentPosition(Cpu *c) { BUF; pthread_mutex_lock(&lock); if (b->align) b->pos = (double)(ARG(1) / (uint32_t)b->align); pthread_mutex_unlock(&lock); RET(DS_OK); }
static void b_SetFormat(Cpu *c) {
    BUF; uint32_t p = ARG(1);
    if (b->primary && p) fprintf(stderr, "[dsound] primary format %u Hz %u ch %u bit\n", LD32(p + 4), LD16(p + 2), LD16(p + 14));
    RET(DS_OK);
}
static void b_SetVolume(Cpu *c) { BUF; b->vol = (int32_t)ARG(1); RET(DS_OK); }
static void b_SetPan(Cpu *c) { BUF; b->pan = (int32_t)ARG(1); RET(DS_OK); }
static void b_SetFrequency(Cpu *c) { BUF; b->freq = (int32_t)ARG(1); RET(DS_OK); }
static void b_Stop(Cpu *c) { BUF; pthread_mutex_lock(&lock); b->playing = 0; pthread_mutex_unlock(&lock); RET(DS_OK); }
static void b_Unlock(Cpu *c) { RET(DS_OK); }
static void b_Restore(Cpu *c) { RET(DS_OK); }

#define M(n, a, f) {#n, a, f}
static const ComMethod buf_m[] = {
    M(QueryInterface, 3, b_QueryInterface), M(AddRef, 1, b_AddRef), M(Release, 1, b_Release), M(GetCaps, 2, b_GetCaps),
    M(GetCurrentPosition, 3, b_GetCurrentPosition), M(GetFormat, 4, b_GetFormat), M(GetVolume, 2, b_GetVolume),
    M(GetPan, 2, b_GetPan), M(GetFrequency, 2, b_GetFrequency), M(GetStatus, 2, b_GetStatus), M(Initialize, 3, b_Initialize),
    M(Lock, 8, b_Lock), M(Play, 4, b_Play), M(SetCurrentPosition, 2, b_SetCurrentPosition), M(SetFormat, 2, b_SetFormat),
    M(SetVolume, 2, b_SetVolume), M(SetPan, 2, b_SetPan), M(SetFrequency, 2, b_SetFrequency), M(Stop, 1, b_Stop),
    M(Unlock, 5, b_Unlock), M(Restore, 1, b_Restore)};
_Static_assert(sizeof buf_m / sizeof *buf_m == 21, "IDirectSoundBuffer has 21 methods");
static ComClass cls_buf = {"DSOUND!IDirectSoundBuffer", 21, buf_m, 0};

// ---- IDirectSound3DBuffer ----------------------------------------------------------------------
static V3 v3(uint32_t a, uint32_t b, uint32_t c3) { V3 v; uint32_t x[3] = {a, b, c3}; memcpy(&v, x, 12); return v; }
static void st_v3(uint32_t p, V3 v) { uint32_t x[3]; memcpy(x, &v, 12); ST32(p, x[0]); ST32(p + 4, x[1]); ST32(p + 8, x[2]); }
static float fa(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t uf(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static void q3_QueryInterface(Cpu *c) { BUF; uint32_t g = LD32(ARG(1)); ST32(ARG(2), g == 0x279AFA86u ? b->obj3d : b->obj); RET(DS_OK); }
static void q3_AddRef(Cpu *c) { BUF; RET((uint32_t)++b->refs); }
static void q3_Release(Cpu *c) { BUF; RET((uint32_t)(--b->refs > 0 ? b->refs : 0)); }
static void q3_GetAllParameters(Cpu *c) {   // DS3DBUFFER: size, pos, vel, inside, outside, orient, outvol, min, max, mode
    BUF; uint32_t p = ARG(1);
    st_v3(p + 4, b->p); st_v3(p + 16, b->v); ST32(p + 28, 360); ST32(p + 32, 360); st_v3(p + 36, (V3){0, 0, 1}); ST32(p + 48, 0);
    ST32(p + 52, uf(b->mind)); ST32(p + 56, uf(b->maxd)); ST32(p + 60, (uint32_t)b->mode);
    RET(DS_OK);
}
static void q3_GetConeAngles(Cpu *c) { if (ARG(1)) ST32(ARG(1), 360); if (ARG(2)) ST32(ARG(2), 360); RET(DS_OK); }
static void q3_GetConeOrientation(Cpu *c) { st_v3(ARG(1), (V3){0, 0, 1}); RET(DS_OK); }
static void q3_GetConeOutsideVolume(Cpu *c) { ST32(ARG(1), 0); RET(DS_OK); }
static void q3_GetMaxDistance(Cpu *c) { BUF; ST32(ARG(1), uf(b->maxd)); RET(DS_OK); }
static void q3_GetMinDistance(Cpu *c) { BUF; ST32(ARG(1), uf(b->mind)); RET(DS_OK); }
static void q3_GetMode(Cpu *c) { BUF; ST32(ARG(1), (uint32_t)b->mode); RET(DS_OK); }
static void q3_GetPosition(Cpu *c) { BUF; st_v3(ARG(1), b->p); RET(DS_OK); }
static void q3_GetVelocity(Cpu *c) { BUF; st_v3(ARG(1), b->v); RET(DS_OK); }
static void q3_SetAllParameters(Cpu *c) {
    BUF; uint32_t p = ARG(1);
    pthread_mutex_lock(&lock);
    b->p = v3(LD32(p + 4), LD32(p + 8), LD32(p + 12)); b->v = v3(LD32(p + 16), LD32(p + 20), LD32(p + 24));
    b->mind = fa(LD32(p + 52)); b->maxd = fa(LD32(p + 56)); b->mode = (int)LD32(p + 60);
    pthread_mutex_unlock(&lock);
    RET(DS_OK);
}
static void q3_ok(Cpu *c) { RET(DS_OK); }
static void q3_SetMaxDistance(Cpu *c) { BUF; b->maxd = fa(ARG(1)); RET(DS_OK); }
static void q3_SetMinDistance(Cpu *c) { BUF; b->mind = fa(ARG(1)); RET(DS_OK); }
static void q3_SetMode(Cpu *c) { BUF; b->mode = (int)ARG(1); RET(DS_OK); }
static void q3_SetPosition(Cpu *c) { BUF; pthread_mutex_lock(&lock); b->p = v3(ARG(1), ARG(2), ARG(3)); pthread_mutex_unlock(&lock); RET(DS_OK); }
static void q3_SetVelocity(Cpu *c) { BUF; b->v = v3(ARG(1), ARG(2), ARG(3)); RET(DS_OK); }
static const ComMethod b3_m[] = {
    M(QueryInterface, 3, q3_QueryInterface), M(AddRef, 1, q3_AddRef), M(Release, 1, q3_Release),
    M(GetAllParameters, 2, q3_GetAllParameters), M(GetConeAngles, 3, q3_GetConeAngles), M(GetConeOrientation, 2, q3_GetConeOrientation),
    M(GetConeOutsideVolume, 2, q3_GetConeOutsideVolume), M(GetMaxDistance, 2, q3_GetMaxDistance), M(GetMinDistance, 2, q3_GetMinDistance),
    M(GetMode, 2, q3_GetMode), M(GetPosition, 2, q3_GetPosition), M(GetVelocity, 2, q3_GetVelocity),
    M(SetAllParameters, 3, q3_SetAllParameters), M(SetConeAngles, 4, q3_ok), M(SetConeOrientation, 5, q3_ok),
    M(SetConeOutsideVolume, 3, q3_ok), M(SetMaxDistance, 3, q3_SetMaxDistance), M(SetMinDistance, 3, q3_SetMinDistance),
    M(SetMode, 3, q3_SetMode), M(SetPosition, 5, q3_SetPosition), M(SetVelocity, 5, q3_SetVelocity)};
_Static_assert(sizeof b3_m / sizeof *b3_m == 21, "IDirectSound3DBuffer has 21 methods");
static ComClass cls_3d = {"DSOUND!IDirectSound3DBuffer", 21, b3_m, 0};

// ---- IDirectSound3DListener -------------------------------------------------------------------
static void l_QueryInterface(Cpu *c) { ST32(ARG(2), ARG(0)); RET(DS_OK); }
static void l_ref(Cpu *c) { RET(1); }
static void l_GetAllParameters(Cpu *c) {   // DS3DLISTENER: size, pos, vel, front, top, dist, rolloff, doppler
    uint32_t p = ARG(1);
    st_v3(p + 4, lis.p); st_v3(p + 16, (V3){0, 0, 0}); st_v3(p + 28, lis.front); st_v3(p + 40, lis.top);
    ST32(p + 52, uf(lis.dist)); ST32(p + 56, uf(lis.rolloff)); ST32(p + 60, uf(1));
    RET(DS_OK);
}
static void l_GetDistanceFactor(Cpu *c) { ST32(ARG(1), uf(lis.dist)); RET(DS_OK); }
static void l_GetDopplerFactor(Cpu *c) { ST32(ARG(1), uf(1)); RET(DS_OK); }
static void l_GetOrientation(Cpu *c) { st_v3(ARG(1), lis.front); st_v3(ARG(2), lis.top); RET(DS_OK); }
static void l_GetPosition(Cpu *c) { st_v3(ARG(1), lis.p); RET(DS_OK); }
static void l_GetRolloffFactor(Cpu *c) { ST32(ARG(1), uf(lis.rolloff)); RET(DS_OK); }
static void l_GetVelocity(Cpu *c) { st_v3(ARG(1), (V3){0, 0, 0}); RET(DS_OK); }
static void l_SetAllParameters(Cpu *c) {
    uint32_t p = ARG(1);
    pthread_mutex_lock(&lock);
    lis.p = v3(LD32(p + 4), LD32(p + 8), LD32(p + 12));
    lis.front = v3(LD32(p + 28), LD32(p + 32), LD32(p + 36)); lis.top = v3(LD32(p + 40), LD32(p + 44), LD32(p + 48));
    lis.dist = fa(LD32(p + 52)); lis.rolloff = fa(LD32(p + 56));
    pthread_mutex_unlock(&lock);
    RET(DS_OK);
}
static void l_SetDistanceFactor(Cpu *c) { lis.dist = fa(ARG(1)); RET(DS_OK); }
static void l_ok(Cpu *c) { RET(DS_OK); }
static void l_SetOrientation(Cpu *c) {
    pthread_mutex_lock(&lock);
    lis.front = v3(ARG(1), ARG(2), ARG(3)); lis.top = v3(ARG(4), ARG(5), ARG(6));
    pthread_mutex_unlock(&lock);
    RET(DS_OK);
}
static void l_SetPosition(Cpu *c) { pthread_mutex_lock(&lock); lis.p = v3(ARG(1), ARG(2), ARG(3)); pthread_mutex_unlock(&lock); RET(DS_OK); }
static void l_SetRolloffFactor(Cpu *c) { lis.rolloff = fa(ARG(1)); RET(DS_OK); }
static const ComMethod lis_m[] = {
    M(QueryInterface, 3, l_QueryInterface), M(AddRef, 1, l_ref), M(Release, 1, l_ref), M(GetAllParameters, 2, l_GetAllParameters),
    M(GetDistanceFactor, 2, l_GetDistanceFactor), M(GetDopplerFactor, 2, l_GetDopplerFactor), M(GetOrientation, 3, l_GetOrientation),
    M(GetPosition, 2, l_GetPosition), M(GetRolloffFactor, 2, l_GetRolloffFactor), M(GetVelocity, 2, l_GetVelocity),
    M(SetAllParameters, 3, l_SetAllParameters), M(SetDistanceFactor, 3, l_SetDistanceFactor), M(SetDopplerFactor, 3, l_ok),
    M(SetOrientation, 8, l_SetOrientation), M(SetPosition, 5, l_SetPosition), M(SetRolloffFactor, 3, l_SetRolloffFactor),
    M(SetVelocity, 5, l_ok), M(CommitDeferredSettings, 1, l_ok)};
_Static_assert(sizeof lis_m / sizeof *lis_m == 18, "IDirectSound3DListener has 18 methods");
ComClass cls_listener = {"DSOUND!IDirectSound3DListener", 18, lis_m, 0};

// ---- IDirectSoundNotify -----------------------------------------------------------------------
static void n_SetNotificationPositions(Cpu *c) {   // (n, DSBPOSITIONNOTIFY {offset, hEvent}[])
    BUF;
    uint32_t n = ARG(1) < 32 ? ARG(1) : 32;
    pthread_mutex_lock(&lock);
    for (uint32_t i = 0; i < n; i++) { b->notify_off[i] = LD32(ARG(2) + 8 * i); b->notify_ev[i] = LD32(ARG(2) + 8 * i + 4); }
    b->notify_n = n;
    pthread_mutex_unlock(&lock);
    RET(DS_OK);
}
static const ComMethod notify_m[] = {M(QueryInterface, 3, q3_QueryInterface), M(AddRef, 1, q3_AddRef), M(Release, 1, q3_Release),
                                     M(SetNotificationPositions, 3, n_SetNotificationPositions)};
static ComClass cls_notify = {"DSOUND!IDirectSoundNotify", 4, notify_m, 0};

// ---- IDirectSound -----------------------------------------------------------------------------
static Buf *buf_alloc(void) {
    for (int i = 0; i < MAXBUF; i++) if (!bufs[i].used) { memset(&bufs[i], 0, sizeof bufs[i]); bufs[i].used = 1; bufs[i].refs = 1; return &bufs[i]; }
    return NULL;
}
static void ds_QueryInterface(Cpu *c) { ST32(ARG(2), ARG(0)); RET(DS_OK); }
static void ds_ref(Cpu *c) { RET(1); }
static void ds_CreateSoundBuffer(Cpu *c) {   // (DSBUFFERDESC*, IDirectSoundBuffer**, outer)
    uint32_t d = ARG(1), flags = LD32(d + 4), bytes = LD32(d + 8), wf = LD32(d + 16);
    pthread_mutex_lock(&lock);
    Buf *b = buf_alloc();
    pthread_mutex_unlock(&lock);
    if (!b) { ST32(ARG(2), 0); RET(E_OUTOFMEMORY); }
    b->primary = (flags & 1) != 0;
    b->is3d = (flags & 0x10) != 0;
    b->mind = 1; b->maxd = 1e9f;
    if (wf) { b->ch = LD16(wf + 2); b->rate = (int)LD32(wf + 4); b->align = LD16(wf + 12); b->bits = LD16(wf + 14); }
    else { b->ch = 2; b->rate = OUT_RATE; b->bits = 16; b->align = 4; }
    if (!b->primary) { b->size = bytes; b->mem = guest_alloc(bytes ? bytes : 4); }
    b->obj = com_new(&cls_buf, b);
    static int logged;
    if (logged++ < 8) fprintf(stderr, "[dsound] CreateSoundBuffer flags %x, %u bytes, %d Hz %d ch %d bit\n", flags, bytes, b->rate, b->ch, b->bits);
    ST32(ARG(2), b->obj);
    RET(DS_OK);
}
static void ds_GetCaps(Cpu *c) {
    uint32_t p = ARG(1), sz = LD32(p);
    memset(G + p + 4, 0, sz > 4 ? sz - 4 : 0);
    ST32(p + 4, 0x0F5F);   // PRIMARY/SECONDARY mono/stereo 8/16, continuous rate, certified
    ST32(p + 8, 100); ST32(p + 12, 200000);   // min/max secondary rate
    ST32(p + 16, 1);                          // primary buffers
    ST32(p + 20, MAXBUF); ST32(p + 24, MAXBUF); ST32(p + 28, MAXBUF);   // max hw mixing buffers
    RET(DS_OK);
}
static void ds_DuplicateSoundBuffer(Cpu *c) {   // (src, **dup)
    Buf *s = com_host(ARG(1));
    if (!s) RET(DSERR_INVALIDPARAM);
    pthread_mutex_lock(&lock);
    Buf *b = buf_alloc();
    if (b) {
        uint32_t keep_used = 1;
        *b = *s; b->used = keep_used; b->refs = 1; b->playing = 0; b->pos = 0; b->notify_n = 0; b->obj3d = b->objnotify = 0;
        b->obj = com_new(&cls_buf, b);
    }
    pthread_mutex_unlock(&lock);
    if (!b) RET(E_OUTOFMEMORY);
    ST32(ARG(2), b->obj);
    RET(DS_OK);
}
static void ds_ok(Cpu *c) { RET(DS_OK); }
static void ds_GetSpeakerConfig(Cpu *c) { ST32(ARG(1), 4); RET(DS_OK); }   // DSSPEAKER_STEREO
static const ComMethod ds_m[] = {
    M(QueryInterface, 3, ds_QueryInterface), M(AddRef, 1, ds_ref), M(Release, 1, ds_ref), M(CreateSoundBuffer, 4, ds_CreateSoundBuffer),
    M(GetCaps, 2, ds_GetCaps), M(DuplicateSoundBuffer, 3, ds_DuplicateSoundBuffer), M(SetCooperativeLevel, 3, ds_ok),
    M(Compact, 1, ds_ok), M(GetSpeakerConfig, 2, ds_GetSpeakerConfig), M(SetSpeakerConfig, 2, ds_ok), M(Initialize, 2, ds_ok)};
_Static_assert(sizeof ds_m / sizeof *ds_m == 11, "IDirectSound has 11 methods");
static ComClass cls_ds = {"DSOUND!IDirectSound", 11, ds_m, 0};

static void imp_DirectSoundCreate(Cpu *c) {   // (guid, **ds, outer)
    static uint32_t obj;
    if (!obj) obj = com_new(&cls_ds, NULL);
    audio_start();
    if (ARG(1)) ST32(ARG(1), obj);
    fprintf(stderr, "[dsound] DirectSoundCreate -> %08x\n", obj);
    RET(DS_OK);
}

const ImportDef dsound_imports[] = {
    {"DSOUND.DLL!DirectSoundCreate", 3, imp_DirectSoundCreate},
    {0, 0, 0},
};
