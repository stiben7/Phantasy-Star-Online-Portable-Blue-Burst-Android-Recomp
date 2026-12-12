// Guest memory, PE image loading and dynamic dispatch for the recompiled code.
#include "recomp.h"
#include "imports.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

uint8_t *G;
uint32_t guest_image_base, guest_image_size;
int guest_map(uint32_t addr, uint32_t size);

int guest_mem_init(void) {
    // Reserve the whole 32-bit guest address space; regions are committed with guest_map().
    void *p = mmap(NULL, 1ull << 32, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) { perror("reserve guest space"); return -1; }
    G = p;
    return guest_map(0x00010000, 0x1000);   // runtime scratch page (cpuid results)
}

int guest_map(uint32_t addr, uint32_t size) {
    uint32_t lo = addr & ~0xFFFu;
    uint64_t hi = ((uint64_t)addr + size + 0xFFF) & ~0xFFFull;
    if (mprotect(G + lo, hi - lo, PROT_READ | PROT_WRITE)) { perror("guest_map"); return -1; }
    return 0;
}

// ---- imports -----------------------------------------------------------------------------
extern const ImportDef seh_imports[], win32_imports[];
static const ImportDef *const import_tables[] = {seh_imports, win32_imports};
typedef struct { char name[160]; const ImportDef *def; int warned; } ImportSlot;
static ImportSlot slots[512];
static int nimports;

static void import_slot_add(const char *name) {
    ImportSlot *s = &slots[nimports++];
    snprintf(s->name, sizeof s->name, "%s", name);
    for (unsigned t = 0; t < sizeof import_tables / sizeof *import_tables && !s->def; t++)
        for (const ImportDef *d = import_tables[t]; d->name; d++)
            if (!strcmp(d->name, name)) { s->def = d; break; }
}

static void call_import(Cpu *c, uint32_t idx) {
    ImportSlot *s = &slots[idx];
    if (!s->def) { fprintf(stderr, "unimplemented import %s (called from %08x)\n", s->name, LD32(R32(ESP))); abort(); }
    if (s->def->fn) s->def->fn(c);
    else { if (!s->warned++) fprintf(stderr, "stub import %s returns 0\n", s->name); W32(EAX, 0); }
    W32(ESP, R32(ESP) + 4 + 4 * s->def->nargs);   // ret N
}

// Copy a PE32 image's headers and sections to their virtual addresses (no relocation: the exe
// has a fixed base of 0x400000, which the 4 GB guest space always has free).
int guest_load_pe(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return -1; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc(n);
    if (fread(d, 1, n, f) != (size_t)n) { fclose(f); free(d); return -1; }
    fclose(f);
    uint32_t pe = rd32(d + 0x3C);
    uint16_t nsec = rd16(d + pe + 6), optsz = rd16(d + pe + 20);
    uint8_t *opt = d + pe + 24;
    uint32_t base = rd32(opt + 28), imgsize = rd32(opt + 56), hdrsize = rd32(opt + 60);
    if (guest_map(base, imgsize)) { free(d); return -1; }
    guest_image_base = base; guest_image_size = imgsize;
    memcpy(G + base, d, hdrsize);
    uint8_t *s = opt + optsz;
    for (int i = 0; i < nsec; i++, s += 40) {
        uint32_t va = rd32(s + 12), rawsz = rd32(s + 16), rawoff = rd32(s + 20);
        if (rawsz && rawoff + rawsz <= (uint32_t)n) memcpy(G + base + va, d + rawoff, rawsz);
    }
    // Point every IAT slot at IMPORT_BASE + 16*i so calls through it reach guest_call.
    uint32_t imp = rd32(opt + 104);
    for (uint32_t desc = base + imp; imp && LD32(desc + 12); desc += 20) {
        char dll[64]; snprintf(dll, sizeof dll, "%s", (char *)G + base + LD32(desc + 12));
        for (char *p = dll; *p; p++) *p = (char)toupper((unsigned char)*p);
        uint32_t ilt = LD32(desc) ? LD32(desc) : LD32(desc + 16), iat = LD32(desc + 16);
        for (uint32_t k = 0; LD32(base + ilt + 4 * k); k++) {
            uint32_t e = LD32(base + ilt + 4 * k);
            char name[160];
            if (e & 0x80000000u) snprintf(name, sizeof name, "%s!#%u", dll, e & 0xFFFF);
            else snprintf(name, sizeof name, "%s!%s", dll, (char *)G + base + e + 2);
            ST32(base + iat + 4 * k, IMPORT_BASE + 16 * (uint32_t)nimports);
            import_slot_add(name);
        }
    }
    free(d);
    return 0;
}

static int table_size(void) { static int n = -1; if (n < 0) for (n = 0; recomp_table[n].fn; n++); return n; }

void guest_call(Cpu *c, uint32_t t) {
    int lo = 0, hi = table_size() - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (recomp_table[m].addr == t) { recomp_table[m].fn(c); return; }
        if (recomp_table[m].addr < t) lo = m + 1; else hi = m - 1;
    }
    if (t >= IMPORT_BASE && t < IMPORT_BASE + 16u * (uint32_t)nimports && !(t & 15)) { call_import(c, (t - IMPORT_BASE) / 16); return; }
    if (seh_try_resume(c, t)) return;                       // longjmps; returns only if not a resume point
    if (t >= 0x401000 && t < 0x8EC000) {                    // .text: code Ghidra didn't make a function
        fprintf(stderr, "guest_call: no recompiled function at code address %08x\n", t);
        abort();
    }
    // Anything else is a call into unmapped / non-code memory: raise an access violation.
    uint32_t info[2] = {8, t};                              // execute access at t
    seh_raise(c, 0xC0000005, t, 2, info);
}

void guest_unsupported(uint32_t fn, const char *why) {
    fprintf(stderr, "guest function %08x was not translated: %s\n", fn, why);
    abort();
}
