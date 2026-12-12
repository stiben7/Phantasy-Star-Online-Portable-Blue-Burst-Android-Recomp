// Start the recompiled game at its real entry point (VC7.1 WinMainCRTStartup, 0x85AB3C).
#include "recomp.h"
#include "win32_kernel.h"
#include <stdio.h>
#include <stdlib.h>

int guest_mem_init(void);
int guest_map(uint32_t addr, uint32_t size);
int guest_load_pe(const char *path);
extern int import_trace, file_trace, seh_trace;

enum { MAIN_STACK_TOP = 0x10000000, MAIN_STACK_SIZE = 16 << 20, ENTRY = 0x0085AB3C };

int game_main(const char *exe, const char *root) {
    import_trace = getenv("IMPORT_TRACE") != NULL;
    file_trace = getenv("FILE_TRACE") != NULL;
    seh_trace = getenv("SEH_TRACE") != NULL;
    if (!realpath(root, host_root)) { perror(root); return 1; }
    if (guest_mem_init() || guest_load_pe(exe)) return 1;
    guest_map(MAIN_STACK_TOP - MAIN_STACK_SIZE, MAIN_STACK_SIZE);
    Cpu *c = calloc(1, sizeof(Cpu));
    guest_thread_init(c, 0, MAIN_STACK_TOP, MAIN_STACK_SIZE);
    uint32_t sp = MAIN_STACK_TOP - 64;
    ST32(sp, 0xFFFF0002u);          // return address of the entry point
    W32(ESP, sp);
    fprintf(stderr, "[boot] game root %s, entering %08x\n", host_root, ENTRY);
    guest_call(c, ENTRY);
    fprintf(stderr, "[boot] entry point returned %u\n", R32(EAX));
    return (int)R32(EAX);
}
