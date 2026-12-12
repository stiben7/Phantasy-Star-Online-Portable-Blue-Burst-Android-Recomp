// Phone side of tests/difftest.py: run each case through the recompiled code.
// usage: difftest PsoBB.exe cases.bin out.bin
#include "recomp.h"
#include <stdio.h>
#include <stdlib.h>

int guest_mem_init(void);
int guest_map(uint32_t addr, uint32_t size);
int guest_load_pe(const char *path);

enum { ARENA = 0x30000000, ARENA_SZ = 0x1000, STACK_TOP = 0x0F000000, RET = 0xDEAD0000 };

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    if (guest_mem_init() || guest_load_pe(argv[1])) return 1;
    guest_map(STACK_TOP - 0x10000, 0x10000);
    guest_map(ARENA, ARENA_SZ);
    FILE *in = fopen(argv[2], "rb"), *out = fopen(argv[3], "wb");
    if (!in || !out) { perror("open"); return 1; }
    uint32_t hdr[2];
    if (fread(hdr, 4, 2, in) != 2 || hdr[0] != 0x46465444) return 1;
    // keep a pristine copy of the image so each case starts from the same globals
    uint32_t base = 0x400000, size = 0x762000;
    uint8_t *pristine = malloc(size); memcpy(pristine, G + base, size);
    for (uint32_t i = 0; i < hdr[1]; i++) {
        uint32_t h[4], args[16];
        if (fread(h, 4, 4, in) != 4 || h[3] > 16 || fread(args, 4, h[3], in) != h[3]) return 1;
        if (fread(G + ARENA, 1, ARENA_SZ, in) != ARENA_SZ) return 1;
        memcpy(G + base, pristine, size);
        Cpu cpu; Cpu *c = &cpu; memset(c, 0, sizeof cpu);
        uint32_t esp = STACK_TOP - 0x100;
        ST32(esp, RET);
        for (uint32_t k = 0; k < h[3]; k++) ST32(esp + 4 + 4 * k, args[k]);
        W32(0x10, esp); W32(0x4, h[1]); W32(0x8, h[2]);
        W16(FPU_CW, 0x027F);
        guest_call(c, h[0]);
        double st0 = f64(R64(0x1100));
        uint32_t o[3] = {h[0], R32(0x0), 1};
        fwrite(o, 4, 3, out); fwrite(&st0, 8, 1, out); fwrite(G + ARENA, 1, ARENA_SZ, out);
    }
    fclose(out);
    printf("ran %u cases\n", hdr[1]);
    return 0;
}
