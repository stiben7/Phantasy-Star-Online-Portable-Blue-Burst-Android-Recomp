// Implementations of the Ghidra CALLOTHER user ops that PsoBB.exe uses
// (3DNow!, MMX, a few SSE ops, x87 transcendental ops, cpuid, rdtsc).
#include "funcs.h"
#include <math.h>
#include <stdio.h>
#include <time.h>

// ---- 80-bit extended <-> double ------------------------------------------------------------
uint64_t ld80(const uint8_t *p) {
    uint64_t m = rd64(p);
    uint16_t se = rd16(p + 8);
    int sign = se >> 15, e = se & 0x7FFF;
    double d;
    if (e == 0 && m == 0) d = 0.0;
    else if (e == 0x7FFF) d = (m << 1) ? NAN : INFINITY;
    else d = ldexp((double)m, e - 16383 - 63);   // rounds the 64-bit mantissa to 53 bits
    return b64(sign ? -d : d);
}

void st80(uint8_t *p, uint64_t bits) {
    double d = f64(bits);
    uint16_t se = (bits >> 63) ? 0x8000 : 0;
    uint64_t m = 0;
    if (isnan(d)) { se |= 0x7FFF; m = 0xC000000000000000ull; }
    else if (isinf(d)) { se |= 0x7FFF; m = 0x8000000000000000ull; }
    else if (d != 0.0) {
        int e; double f = frexp(fabs(d), &e);            // f in [0.5, 1)
        m = (uint64_t)ldexp(f, 64);                     // explicit integer bit at 63
        se |= (uint16_t)(e - 1 + 16383);
    }
    wr64(p, m); wr16(p + 8, se);
}

// ---- helpers for packed lanes -------------------------------------------------------------
static inline float lo(uint64_t v) { return f32(v); }
static inline float hi(uint64_t v) { return f32(v >> 32); }
static inline uint64_t pk(float a, float b) { return (uint64_t)b32(a) | (uint64_t)b32(b) << 32; }
static inline uint64_t pku(uint32_t a, uint32_t b) { return (uint64_t)a | (uint64_t)b << 32; }

// ---- 3DNow! --------------------------------------------------------------------------------
uint64_t U_PackedFloatingADD(Cpu *c, uint64_t a, uint64_t b) { return pk(lo(a) + lo(b), hi(a) + hi(b)); }
uint64_t U_PackedFloatingSUB(Cpu *c, uint64_t a, uint64_t b) { return pk(lo(a) - lo(b), hi(a) - hi(b)); }
uint64_t U_PackedFloatingSUBR(Cpu *c, uint64_t a, uint64_t b) { return pk(lo(b) - lo(a), hi(b) - hi(a)); }
uint64_t U_PackedFloatingMUL(Cpu *c, uint64_t a, uint64_t b) { return pk(lo(a) * lo(b), hi(a) * hi(b)); }
uint64_t U_PackedFloatingMAX(Cpu *c, uint64_t a, uint64_t b) { return pk(lo(a) > lo(b) ? lo(a) : lo(b), hi(a) > hi(b) ? hi(a) : hi(b)); }
uint64_t U_PackedFloatingMIN(Cpu *c, uint64_t a, uint64_t b) { return pk(lo(a) < lo(b) ? lo(a) : lo(b), hi(a) < hi(b) ? hi(a) : hi(b)); }
uint64_t U_PackedFloatingCompareEQ(Cpu *c, uint64_t a, uint64_t b) { return pku(lo(a) == lo(b) ? ~0u : 0, hi(a) == hi(b) ? ~0u : 0); }
uint64_t U_PackedFloatingCompareGE(Cpu *c, uint64_t a, uint64_t b) { return pku(lo(a) >= lo(b) ? ~0u : 0, hi(a) >= hi(b) ? ~0u : 0); }
uint64_t U_PackedFloatingCompareGT(Cpu *c, uint64_t a, uint64_t b) { return pku(lo(a) > lo(b) ? ~0u : 0, hi(a) > hi(b) ? ~0u : 0); }
uint64_t U_PackedFloatingAccumulate(Cpu *c, uint64_t a, uint64_t b) { return pk(lo(a) + hi(a), lo(b) + hi(b)); }
uint64_t U_PackedFloatingNegAccumulate(Cpu *c, uint64_t a, uint64_t b) { return pk(lo(a) - hi(a), lo(b) - hi(b)); }
uint64_t U_PackedFloatingPosNegAccumulate(Cpu *c, uint64_t a, uint64_t b) { return pk(lo(a) - hi(a), lo(b) + hi(b)); }
// Reciprocal / rsqrt: the "approximation" is exact here, and the iteration steps use the
// Newton formulas so that any sequence the game uses converges to the exact value.
uint64_t U_FloatingReciprocalAprox(Cpu *c, uint64_t a, uint64_t b) { float r = 1.0f / lo(b); return pk(r, r); }
uint64_t U_PackedFloatingReciprocalSQRAprox(Cpu *c, uint64_t a, uint64_t b) { float r = 1.0f / sqrtf(fabsf(lo(b))); return pk(r, r); }
uint64_t U_PackedFloatingReciprocalIter1(Cpu *c, uint64_t b, uint64_t x) { return pk(1.0f - lo(b) * lo(x), 1.0f - hi(b) * hi(x)); }
uint64_t U_PackedFloatingReciprocalSQRIter1(Cpu *c, uint64_t x2, uint64_t a) { return pk((1.0f - lo(a) * lo(x2)) * 0.5f, (1.0f - hi(a) * hi(x2)) * 0.5f); }
uint64_t U_PackedFloatingReciprocalIter2(Cpu *c, uint64_t r, uint64_t x) { return pk(lo(x) + lo(x) * lo(r), hi(x) + hi(x) * hi(r)); }
static inline uint32_t sat_f2i(float f) { return (uint32_t)(f >= 2147483647.0f ? 0x7FFFFFFF : f <= -2147483648.0f ? 0x80000000 : (int32_t)f); }
uint64_t U_PackedFloatingToIntDwordConv(Cpu *c, uint64_t a, uint64_t b) { return pku(sat_f2i(lo(b)), sat_f2i(hi(b))); }
uint64_t U_PackedIntToFloatingDwordConv(Cpu *c, uint64_t a, uint64_t b) { return pk((float)(int32_t)b, (float)(int32_t)(b >> 32)); }
uint64_t U_PackedSwapDWords(Cpu *c, uint64_t a, uint64_t b) { return (b >> 32) | (b << 32); }
void U_FastExitMediaState(Cpu *c) {}

// ---- MMX -----------------------------------------------------------------------------------
static inline int16_t w16(uint64_t v, int i) { return (int16_t)(v >> (16 * i)); }
static inline int16_t sat16(int32_t x) { return x > 32767 ? 32767 : x < -32768 ? -32768 : (int16_t)x; }
static inline int8_t sat8(int32_t x) { return x > 127 ? 127 : x < -128 ? -128 : (int8_t)x; }
uint64_t U_pmaddwd(Cpu *c, uint64_t a, uint64_t b) {
    return pku((uint32_t)(w16(a, 0) * w16(b, 0) + w16(a, 1) * w16(b, 1)), (uint32_t)(w16(a, 2) * w16(b, 2) + w16(a, 3) * w16(b, 3)));
}
uint64_t U_packssdw(Cpu *c, uint64_t a, uint64_t b) {
    int32_t s[4] = {(int32_t)a, (int32_t)(a >> 32), (int32_t)b, (int32_t)(b >> 32)}; uint64_t r = 0;
    for (int i = 0; i < 4; i++) r |= (uint64_t)(uint16_t)sat16(s[i]) << (16 * i);
    return r;
}
uint64_t U_packsswb(Cpu *c, uint64_t a, uint64_t b) {
    uint64_t r = 0;
    for (int i = 0; i < 4; i++) r |= (uint64_t)(uint8_t)sat8(w16(a, i)) << (8 * i);
    for (int i = 0; i < 4; i++) r |= (uint64_t)(uint8_t)sat8(w16(b, i)) << (8 * (i + 4));
    return r;
}
uint64_t U_psubsw(Cpu *c, uint64_t a, uint64_t b) {
    uint64_t r = 0;
    for (int i = 0; i < 4; i++) r |= (uint64_t)(uint16_t)sat16(w16(a, i) - w16(b, i)) << (16 * i);
    return r;
}
uint64_t U_psllw(Cpu *c, uint64_t a, uint64_t n) {
    if (n > 15) return 0;
    uint64_t r = 0;
    for (int i = 0; i < 4; i++) r |= (uint64_t)(uint16_t)((uint16_t)w16(a, i) << n) << (16 * i);
    return r;
}
uint64_t U_psraw(Cpu *c, uint64_t a, uint64_t n) {
    if (n > 15) n = 15;
    uint64_t r = 0;
    for (int i = 0; i < 4; i++) r |= (uint64_t)(uint16_t)(w16(a, i) >> n) << (16 * i);
    return r;
}

// ---- SSE -----------------------------------------------------------------------------------
static inline float l4(u128 v, int i) { return f32((uint64_t)(v >> (32 * i))); }
static u128 pk4(const float *f) { u128 r = 0; for (int i = 0; i < 4; i++) r |= (u128)b32(f[i]) << (32 * i); return r; }
u128 U_minps(Cpu *c, u128 a, u128 b) { float f[4]; for (int i = 0; i < 4; i++) f[i] = l4(a, i) < l4(b, i) ? l4(a, i) : l4(b, i); return pk4(f); }
u128 U_maxps(Cpu *c, u128 a, u128 b) { float f[4]; for (int i = 0; i < 4; i++) f[i] = l4(a, i) > l4(b, i) ? l4(a, i) : l4(b, i); return pk4(f); }
u128 U_rcpps(Cpu *c, u128 a, u128 b) { float f[4]; for (int i = 0; i < 4; i++) f[i] = 1.0f / l4(b, i); return pk4(f); }
uint32_t U_movmskpd(Cpu *c, uint32_t d, u128 v) { return (uint32_t)((v >> 63) & 1) | (uint32_t)((v >> 126) & 2); }
void U__fxsave(Cpu *c, uint32_t addr) {}

// ---- x87 transcendental ----------------------------------------------------------------------
uint64_t U_fsin(Cpu *c, uint64_t x) { return b64(sin(f64(x))); }
uint64_t U_fcos(Cpu *c, uint64_t x) { return b64(cos(f64(x))); }
uint64_t U_fpatan(Cpu *c, uint64_t st1, uint64_t st0) { return b64(atan2(f64(st1), f64(st0))); }
uint16_t U_ffree(Cpu *c, uint64_t st) { return R16(0x10a4); }

// ---- misc ----------------------------------------------------------------------------------
void U_LOCK(Cpu *c) {}
void U_UNLOCK(Cpu *c) {}
uint32_t U_swi(Cpu *c, uint8_t n) { fprintf(stderr, "guest int %u at eip %08x\n", n, R32(0x284)); return 0; }
uint64_t U_rdtsc(Cpu *c) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return ((uint64_t)t.tv_sec * 1000000000ull + t.tv_nsec) * 3;   // pretend 3 GHz
}

// cpuid: Ghidra's ops return the address of a 16-byte EAX/EBX/ECX/EDX block. We report a
// Pentium 4-class Intel CPU with MMX, SSE and SSE2.
#define CPUID_BLOCK 0x00010000u
uint32_t U_cpuid(Cpu *c, uint32_t leaf) {
    uint32_t r[4] = {0, 0, 0, 0};
    switch (leaf) {
    case 0: r[0] = 2; memcpy(&r[1], "Genu", 4); memcpy(&r[3], "ineI", 4); memcpy(&r[2], "ntel", 4); break;
    case 1: r[0] = 0x00000F29; r[3] = (1u << 0) | (1u << 4) | (1u << 8) | (1u << 15) | (1u << 23) | (1u << 24) | (1u << 25) | (1u << 26); break;
    case 0x80000000u: r[0] = 0x80000004u; break;
    case 0x80000002u: memcpy(r, "PsoBB Android CP", 16); break;
    case 0x80000003u: memcpy(r, "U (recompiled)\0\0", 16); break;
    default: break;
    }
    memcpy(G + CPUID_BLOCK, r, 16);
    return CPUID_BLOCK;
}

// Port I/O only appears in data that Ghidra disassembled as code; it is never really executed.
void U_out(Cpu *c, uint16_t port, uint8_t v) { fprintf(stderr, "guest OUT instruction at eip %08x\n", R32(0x284)); }
u128 U_rcpss(Cpu *c, u128 a, u128 b) { float f[4]; for (int i = 0; i < 4; i++) f[i] = l4(a, i); f[0] = 1.0f / l4(b, 0); return pk4(f); }
u128 U_rsqrtss(Cpu *c, u128 a, u128 b) { float f[4]; for (int i = 0; i < 4; i++) f[i] = l4(a, i); f[0] = 1.0f / sqrtf(l4(b, 0)); return pk4(f); }
