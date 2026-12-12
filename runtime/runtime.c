// Guest memory, PE image loading and dynamic dispatch for the recompiled code.
#include "recomp.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

uint8_t *G;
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
    memcpy(G + base, d, hdrsize);
    uint8_t *s = opt + optsz;
    for (int i = 0; i < nsec; i++, s += 40) {
        uint32_t va = rd32(s + 12), rawsz = rd32(s + 16), rawoff = rd32(s + 20);
        if (rawsz && rawoff + rawsz <= (uint32_t)n) memcpy(G + base + va, d + rawoff, rawsz);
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
    fprintf(stderr, "guest_call: no recompiled function at %08x\n", t);
    abort();
}

void guest_unsupported(uint32_t fn, const char *why) {
    fprintf(stderr, "guest function %08x was not translated: %s\n", fn, why);
    abort();
}
