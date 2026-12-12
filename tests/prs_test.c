// Run the recompiled PRS decompressor (FUN_00788154) on files and print size + FNV-1a hash
// of the output, to compare against analysis/tools/prs.py on the PC.
// usage: prs_test PsoBB.exe file.prs...
#include "recomp.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

int guest_mem_init(void);
int guest_map(uint32_t addr, uint32_t size);
int guest_load_pe(const char *path);
void f_788154(Cpu *c);

enum { STACK_TOP = 0x0F000000, SRC = 0x10000000, DST = 0x40000000, DST_MAX = 0x08000000 };

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s PsoBB.exe file.prs...\n", argv[0]); return 2; }
    if (guest_mem_init() || guest_load_pe(argv[1])) return 1;
    guest_map(STACK_TOP - 0x100000, 0x100000);
    guest_map(DST, DST_MAX);
    for (int i = 2; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        if (!f) { perror(argv[i]); return 1; }
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        guest_map(SRC, (uint32_t)n + 16);
        if (fread(G + SRC, 1, n, f) != (size_t)n) return 1;
        fclose(f);
        memset(G + DST, 0, DST_MAX);

        Cpu cpu; Cpu *c = &cpu; memset(c, 0, sizeof cpu);
        uint32_t esp = STACK_TOP - 16;
        ST32(esp, 0xDEAD0000u); ST32(esp + 4, SRC); ST32(esp + 8, DST);   // ret, src, dst (cdecl)
        W32(0x10, esp);
        struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
        f_788154(c);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        uint32_t len = R32(0x0), h = 2166136261u;
        if (len > DST_MAX) { printf("%s: bad length %u\n", argv[i], len); continue; }
        for (uint32_t k = 0; k < len; k++) h = (h ^ G[DST + k]) * 16777619u;
        printf("%s in=%ld out=%u fnv=%08x esp_ok=%d %.2f ms\n", argv[i], n, len, h,
               R32(0x10) == esp + 4, (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6);
    }
    return 0;
}
