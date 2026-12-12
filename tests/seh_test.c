// SEH test on the real per-frame check FUN_00841330: with [0xADC8FC] != 0 it calls the bad
// address 0xFFFFFC45 inside __try; the filter returns EXECUTE_HANDLER, _except_handler3 unwinds
// and calls the __except block, which clears the flag globals and returns normally.
// usage: seh_test PsoBB.exe
#include "recomp.h"
#include "imports.h"
#include <stdio.h>
#include <time.h>
#include <stdlib.h>

int guest_mem_init(void);
int guest_map(uint32_t addr, uint32_t size);
int guest_load_pe(const char *path);
void f_841330(Cpu *c);

enum { STACK_TOP = 0x0F000000, STACK_SZ = 0x100000 };

static int run_once(Cpu *c, int verbose) {
    ST32(0xADC8FC, 1); ST32(0xADC958, 0x11); ST32(0xADC8F8, 0x22); ST32(0xADC91C, 0x33);
    uint32_t esp = STACK_TOP - 0x1000;
    ST32(esp, 0xDEAD0000u);
    W32(ESP, esp); W32(EBP, 0x12345678); W32(EBX, 0xB0B0B0B0); W32(ESI, 0x51515151); W32(EDI, 0xD1D1D1D1);
    f_841330(c);
    int ok = R32(ESP) == esp + 4 && LD32(R32(FS_BASE)) == 0xFFFFFFFFu && c->frames == NULL &&
             LD32(0xADC8FC) == 0 && LD32(0xADC958) == 0 && LD32(0xADC8F8) == 0 && LD32(0xADC91C) == 0 &&
             R32(EBP) == 0x12345678 && R32(EBX) == 0xB0B0B0B0 && R32(ESI) == 0x51515151 && R32(EDI) == 0xD1D1D1D1;
    if (verbose || !ok)
        printf("esp %08x (want %08x) fs:[0] %08x frames %p flags %x %x %x %x ebp %08x ebx %08x esi %08x edi %08x -> %s\n",
               R32(ESP), esp + 4, LD32(R32(FS_BASE)), (void *)c->frames, LD32(0xADC8FC), LD32(0xADC958),
               LD32(0xADC8F8), LD32(0xADC91C), R32(EBP), R32(EBX), R32(ESI), R32(EDI), ok ? "OK" : "FAIL");
    return ok;
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    if (guest_mem_init() || guest_load_pe(argv[1])) return 1;
    guest_map(STACK_TOP - STACK_SZ, STACK_SZ);
    Cpu cpu; Cpu *c = &cpu; memset(c, 0, sizeof cpu);
    guest_thread_init(c, 0, STACK_TOP, STACK_SZ);
    extern int seh_trace; seh_trace = getenv("SEH_TRACE") != NULL;
    if (!run_once(c, 1)) return 1;
    seh_trace = 0;
    int n = 10000, good = 0;
    struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
    for (int i = 0; i < n; i++) good += run_once(c, 0);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double us = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / 1e3 / n;
    printf("%d/%d repeated runs OK, %.2f us per fault+recovery\n", good, n, us);
    return good == n ? 0 : 1;
}
