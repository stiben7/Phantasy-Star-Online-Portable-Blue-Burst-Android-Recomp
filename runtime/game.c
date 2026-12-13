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

// Ephinea's NPC scripts (data/map_*_j.bin, English text) use three script commands that its DLL adds
// to the game's script interpreter (handler table 0x9CCC00: 8-byte entries {argument wrapper,
// implementation}, F9xx at index 0x200 + xx; the stock table ends at F961 and the rest is zero).
//   F969(reg, 0x68, 0): a player-mode query; the scripts treat 1 as a restricted mode (the merchant
//     won't gamble, the news girl has no news) and 0 as a normal player, which is what we answer.
//   F96D(n) / F96E(): bracket the Principal's and the lab's cutscenes, after the script itself has
//     hidden the HUD and stopped the player; nothing to do here.
// Arguments of a stack-argument command start at 0xA954CC (4 bytes each); the register file is at
// [0xA954B0]. The wrapper 0x6B1028 calls the implementation and then clears the argument count.
enum { SCRIPT_TABLE = 0x9CCC00, ARGS_WRAPPER = 0x6B1028, NOP_IMPL = 0x61CDB0, SCRIPT_ARGS = 0xA954CC, SCRIPT_REGS = 0xA954B0 };
static void guest_ret(Cpu *c) { W32(EIP, LD32(R32(ESP))); W32(ESP, R32(ESP) + 4); }
static void script_f969(Cpu *c) {
    static int logged;
    if (!logged++) fprintf(stderr, "[script] F969 mode query (%x, %x): answering 0\n", LD32(SCRIPT_ARGS + 4), LD32(SCRIPT_ARGS + 8));
    ST32(LD32(SCRIPT_REGS) + 4 * LD8(SCRIPT_ARGS), 0);
    guest_ret(c);
}
static void add_script_command(uint32_t op, uint32_t impl) {
    uint32_t e = SCRIPT_TABLE + 8 * (0x200 + (op & 0xFF));
    if (LD32(e)) return;                     // the game already has one
    ST32(e, ARGS_WRAPPER); ST32(e + 4, impl);
}

int game_main(const char *exe, const char *root) {
    import_trace = getenv("IMPORT_TRACE") != NULL;
    file_trace = getenv("FILE_TRACE") != NULL;
    seh_trace = getenv("SEH_TRACE") != NULL;
    if (!realpath(root, host_root)) { perror(root); return 1; }
    if (guest_mem_init() || guest_load_pe(exe)) return 1;
    guest_map(MAIN_STACK_TOP - MAIN_STACK_SIZE, MAIN_STACK_SIZE);
    add_script_command(0xF969, port_fn_addr(script_f969));
    add_script_command(0xF96D, NOP_IMPL);
    add_script_command(0xF96E, NOP_IMPL);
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
