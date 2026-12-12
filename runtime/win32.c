// Win32 API implementations (the start of the HAL). Entries with fn == NULL are logged stubs.
#include "imports.h"

// VirtualQuery(lpAddress, lpBuffer, dwLength) -> MEMORY_BASIC_INFORMATION (28 bytes).
// Only used by the CRT's SEH validation, which wants to know whether an address is in the image.
static void imp_VirtualQuery(Cpu *c) {
    uint32_t a = ARG(0), buf = ARG(1), len = ARG(2);
    if (len < 28) { W32(EAX, 0); return; }
    uint32_t page = a & ~0xFFFu, in_img = a >= guest_image_base && a < guest_image_base + guest_image_size;
    ST32(buf + 0, page);
    ST32(buf + 4, in_img ? guest_image_base : page);           // AllocationBase
    ST32(buf + 8, in_img ? 0x80 : 0x04);                       // AllocationProtect
    ST32(buf + 12, in_img ? guest_image_base + guest_image_size - page : 0x1000);
    ST32(buf + 16, 0x1000);                                    // MEM_COMMIT
    ST32(buf + 20, in_img ? 0x02 : 0x04);                      // PAGE_READONLY / PAGE_READWRITE
    ST32(buf + 24, in_img ? 0x1000000 : 0x20000);              // MEM_IMAGE / MEM_PRIVATE
    W32(EAX, 28);
}

// Interlocked*: real atomics on guest memory (the game runs several threads).
#define GP32(a) ((uint32_t *)(G + (uint32_t)(a)))
static void imp_InterlockedExchange(Cpu *c) { W32(EAX, __atomic_exchange_n(GP32(ARG(0)), ARG(1), __ATOMIC_SEQ_CST)); }
static void imp_InterlockedIncrement(Cpu *c) { W32(EAX, __atomic_add_fetch(GP32(ARG(0)), 1, __ATOMIC_SEQ_CST)); }
static void imp_InterlockedDecrement(Cpu *c) { W32(EAX, __atomic_sub_fetch(GP32(ARG(0)), 1, __ATOMIC_SEQ_CST)); }
static void imp_InterlockedExchangeAdd(Cpu *c) { W32(EAX, __atomic_fetch_add(GP32(ARG(0)), ARG(1), __ATOMIC_SEQ_CST)); }
static void imp_InterlockedCompareExchange(Cpu *c) {
    uint32_t expected = ARG(2);
    __atomic_compare_exchange_n(GP32(ARG(0)), &expected, ARG(1), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    W32(EAX, expected);   // the initial value either way
}

const ImportDef win32_imports[] = {
    {"KERNEL32.DLL!InterlockedExchange", 2, imp_InterlockedExchange},
    {"KERNEL32.DLL!InterlockedIncrement", 1, imp_InterlockedIncrement},
    {"KERNEL32.DLL!InterlockedDecrement", 1, imp_InterlockedDecrement},
    {"KERNEL32.DLL!InterlockedExchangeAdd", 2, imp_InterlockedExchangeAdd},
    {"KERNEL32.DLL!InterlockedCompareExchange", 3, imp_InterlockedCompareExchange},
    {"KERNEL32.DLL!VirtualQuery", 3, imp_VirtualQuery},
    {"IMM32.DLL!ImmGetContext", 1, 0},
    {"IMM32.DLL!ImmAssociateContext", 2, 0},
    {"IMM32.DLL!ImmIsIME", 1, 0},
    {"USER32.DLL!SetWindowLongA", 3, 0},
    {0, 0, 0},
};
