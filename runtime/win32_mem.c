// Guest memory management: VirtualAlloc over a 64 KB-granular region, and one thread-safe heap
// used for every Win32 heap (HeapAlloc, GlobalAlloc, LocalAlloc) and host-side guest allocations.
#include "imports.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

int guest_map(uint32_t addr, uint32_t size);

enum { VA_LO = 0x20000000u, VA_HI = 0x7F000000u, GRAN = 0x10000u, NGRAN = (VA_HI - VA_LO) / GRAN };
static uint16_t va_len[NGRAN];      // allocation length (granules) at its first granule, 0 = free
static uint8_t va_used[NGRAN];
static pthread_mutex_t va_lock = PTHREAD_MUTEX_INITIALIZER;

uint32_t virtual_alloc(uint32_t addr, uint32_t size) {
    uint32_t n = (size + GRAN - 1) / GRAN;
    if (!n || n > 0xFFFF) return 0;
    pthread_mutex_lock(&va_lock);
    uint32_t found = 0xFFFFFFFFu;
    if (addr >= VA_LO && addr < VA_HI && va_used[(addr - VA_LO) / GRAN]) {   // commit inside a reservation
        pthread_mutex_unlock(&va_lock);
        return addr;
    }
    for (uint32_t i = 0, run = 0; i < NGRAN; i++) {
        run = va_used[i] ? 0 : run + 1;
        if (run == n) { found = i + 1 - n; break; }
    }
    if (found == 0xFFFFFFFFu) { pthread_mutex_unlock(&va_lock); return 0; }
    for (uint32_t i = 0; i < n; i++) va_used[found + i] = 1;
    va_len[found] = (uint16_t)n;
    pthread_mutex_unlock(&va_lock);
    uint32_t a = VA_LO + found * GRAN;
    guest_map(a, n * GRAN);
    memset(G + a, 0, n * GRAN);
    return a;
}

static void virtual_release(uint32_t addr) {
    if (addr < VA_LO || addr >= VA_HI) return;
    if (getenv("HEAP_TRACE")) fprintf(stderr, "[heap] release %08x\n", addr);
    uint32_t g = (addr - VA_LO) / GRAN;
    pthread_mutex_lock(&va_lock);
    uint32_t n = va_len[g];
    for (uint32_t i = 0; i < n; i++) va_used[g + i] = 0;
    va_len[g] = 0;
    pthread_mutex_unlock(&va_lock);
    if (n) { madvise(G + addr, n * GRAN, MADV_DONTNEED); mprotect(G + addr, n * GRAN, PROT_NONE); }
}

// ---- heap ----------------------------------------------------------------------------------
// Blocks have an 8-byte header {size, magic}. Small sizes (<= 4 KB) use per-16-byte-class free
// lists; larger ones a first-fit list; >= 1 MB goes straight to VirtualAlloc.
#define MAGIC_USED 0xA110C8EDu
#define MAGIC_BIG 0xB16B10C5u
enum { NCLASS = 256, ARENA = 16 << 20 };
static uint32_t free_small[NCLASS + 1], free_large, arena_cur, arena_end;
static pthread_mutex_t heap_lock = PTHREAD_MUTEX_INITIALIZER;

static uint32_t carve(uint32_t total) {
    if (arena_cur + total > arena_end) {
        uint32_t sz = total > ARENA ? total : ARENA;
        arena_cur = virtual_alloc(0, sz);
        if (!arena_cur) return 0;
        arena_end = arena_cur + ((sz + GRAN - 1) & ~(GRAN - 1));
    }
    uint32_t p = arena_cur; arena_cur += total;
    return p;
}

uint32_t guest_alloc(uint32_t size) {
    uint32_t total = (size + 8 + 15) & ~15u;
    if (total < 16) total = 16;
    if (total >= (1u << 20)) {
        uint32_t p = virtual_alloc(0, total);
        if (getenv("HEAP_TRACE")) fprintf(stderr, "[heap] big alloc %x -> %08x..%08x\n", size, p + 8, p + 8 + size);
        if (!p) return 0;
        ST32(p, size); ST32(p + 4, MAGIC_BIG);
        return p + 8;
    }
    pthread_mutex_lock(&heap_lock);
    uint32_t p = 0, cls = total / 16;
    if (cls <= NCLASS && free_small[cls]) { p = free_small[cls]; free_small[cls] = LD32(p + 8); }
    else if (cls > NCLASS) {
        for (uint32_t prev = 0, q = free_large; q; prev = q, q = LD32(q + 8))
            if (LD32(q) >= total) {
                if (prev) ST32(prev + 8, LD32(q + 8)); else free_large = LD32(q + 8);
                p = q; total = LD32(q); break;
            }
    }
    if (!p) p = carve(total);
    pthread_mutex_unlock(&heap_lock);
    if (!p) return 0;
    ST32(p, total); ST32(p + 4, MAGIC_USED);
    memset(G + p + 8, 0, total - 8);
    return p + 8;
}

static uint32_t block_size(uint32_t p) { return LD32(p - 4) == MAGIC_BIG ? LD32(p - 8) : LD32(p - 8) - 8; }

void guest_free(uint32_t p) {
    if (!p) return;
    uint32_t h = p - 8;
    if (p >= VA_LO && p < VA_HI && !(p % GRAN) && va_len[(p - VA_LO) / GRAN]) {   // a VirtualAlloc block
        fprintf(stderr, "guest_free: %08x is a VirtualAlloc block, releasing it\n", p);
        virtual_release(p); return;
    }
    if (h < VA_LO || h >= VA_HI || !va_used[(h - VA_LO) / GRAN]) { fprintf(stderr, "guest_free: %08x is not heap memory\n", p); return; }
    if (LD32(h + 4) == MAGIC_BIG) { virtual_release(h); return; }
    if (LD32(h + 4) != MAGIC_USED) { fprintf(stderr, "guest_free: bad block %08x\n", p); return; }
    uint32_t total = LD32(h), cls = total / 16;
    pthread_mutex_lock(&heap_lock);
    ST32(h + 4, 0);
    if (cls <= NCLASS) { ST32(h + 8, free_small[cls]); free_small[cls] = h; }
    else { ST32(h + 8, free_large); free_large = h; }
    pthread_mutex_unlock(&heap_lock);
}

static uint32_t guest_realloc(uint32_t p, uint32_t size) {
    if (!p) return guest_alloc(size);
    uint32_t old = block_size(p);
    if (size <= old && LD32(p - 4) == MAGIC_USED) return p;
    uint32_t q = guest_alloc(size);
    if (!q) return 0;
    memcpy(G + q, G + p, old < size ? old : size);
    guest_free(p);
    return q;
}

uint32_t guest_strdup(const char *s) {
    uint32_t n = (uint32_t)strlen(s) + 1, p = guest_alloc(n);
    memcpy(G + p, s, n);
    return p;
}

// ---- imports -------------------------------------------------------------------------------
enum { HEAP_HANDLE = 0x00150000 };
static void imp_HeapCreate(Cpu *c) { W32(EAX, HEAP_HANDLE); }
static void imp_GetProcessHeap(Cpu *c) { W32(EAX, HEAP_HANDLE); }
static void imp_HeapDestroy(Cpu *c) { W32(EAX, 1); }
static void imp_HeapAlloc(Cpu *c) { W32(EAX, guest_alloc(ARG(2))); }
static void imp_HeapFree(Cpu *c) { guest_free(ARG(2)); W32(EAX, 1); }
static void imp_HeapReAlloc(Cpu *c) {
    uint32_t p = ARG(2), size = ARG(3);
    if (ARG(1) & 0x10) { W32(EAX, size <= block_size(p) ? p : 0); return; }   // HEAP_REALLOC_IN_PLACE_ONLY
    uint32_t old = p ? block_size(p) : 0, q = guest_realloc(p, size);
    if (q && size > old) memset(G + q + old, 0, size - old);
    W32(EAX, q);
}
static void imp_HeapSize(Cpu *c) { W32(EAX, block_size(ARG(2))); }
static void imp_VirtualAlloc(Cpu *c) { W32(EAX, virtual_alloc(ARG(0), ARG(1))); }
static void imp_VirtualFree(Cpu *c) { if (ARG(2) & 0x8000) virtual_release(ARG(0)); W32(EAX, 1); }
static void imp_VirtualProtect(Cpu *c) { if (ARG(3)) ST32(ARG(3), 0x04); W32(EAX, 1); }
static int mapped(uint32_t a, uint32_t n) {
    for (uint32_t p = a & ~0xFFFu; p < a + n; p += 0x1000)
        if (msync(G + p, 1, MS_ASYNC) && errno == ENOMEM) return 0;   // cheap "is this page mapped"
    return 1;
}
static void imp_IsBadReadPtr(Cpu *c) { W32(EAX, ARG(0) == 0 || !mapped(ARG(0), ARG(1) ? ARG(1) : 1)); }
static void imp_IsBadWritePtr(Cpu *c) { W32(EAX, ARG(0) == 0 || !mapped(ARG(0), ARG(1) ? ARG(1) : 1)); }
static void imp_IsBadCodePtr(Cpu *c) { W32(EAX, ARG(0) < 0x401000 || ARG(0) >= 0x8EC000); }

const ImportDef mem_imports[] = {
    {"KERNEL32.DLL!HeapCreate", 3, imp_HeapCreate},
    {"KERNEL32.DLL!HeapDestroy", 1, imp_HeapDestroy},
    {"KERNEL32.DLL!GetProcessHeap", 0, imp_GetProcessHeap},
    {"KERNEL32.DLL!HeapAlloc", 3, imp_HeapAlloc},
    {"KERNEL32.DLL!HeapFree", 3, imp_HeapFree},
    {"KERNEL32.DLL!HeapReAlloc", 4, imp_HeapReAlloc},
    {"KERNEL32.DLL!HeapSize", 3, imp_HeapSize},
    {"KERNEL32.DLL!VirtualAlloc", 4, imp_VirtualAlloc},
    {"KERNEL32.DLL!VirtualFree", 3, imp_VirtualFree},
    {"KERNEL32.DLL!VirtualProtect", 4, imp_VirtualProtect},
    {"KERNEL32.DLL!IsBadReadPtr", 2, imp_IsBadReadPtr},
    {"KERNEL32.DLL!IsBadWritePtr", 2, imp_IsBadWritePtr},
    {"KERNEL32.DLL!IsBadCodePtr", 1, imp_IsBadCodePtr},
    {0, 0, 0},
};

// ---- debug: memory snapshot ---------------------------------------------------------------
// With MEM_DUMP set, creating <host_root>/dumpreq makes the next frame write memdump.bin:
// records {u32 addr, u32 len, bytes} for the image's data sections and every used heap block
// under 1 MB. For finding game variables by comparing snapshots.
#include <sys/stat.h>
#include "win32_kernel.h"
static void dump_range(FILE *f, uint32_t a, uint32_t n) { fwrite(&a, 4, 1, f); fwrite(&n, 4, 1, f); fwrite(G + a, 1, n, f); }
void mem_dump_check(void) {
    static int on = -1; static unsigned tick;
    if (on < 0) on = getenv("MEM_DUMP") != NULL;
    if (!on || (tick++ % 15)) return;
    char req[1100], out[1100]; struct stat st;
    snprintf(req, sizeof req, "%s/dumpreq", host_root);
    if (stat(req, &st) != 0) return;
    remove(req);
    snprintf(out, sizeof out, "%s/memdump.bin", host_root);
    FILE *f = fopen(out, "wb"); if (!f) return;
    dump_range(f, 0x8F8000, 0x268000);   // .data .. end of image
    pthread_mutex_lock(&va_lock);
    for (uint32_t i = 0; i < NGRAN; i++) if (va_len[i] && (va_len[i] < 16 || va_len[i] == ARENA / GRAN)) dump_range(f, VA_LO + i * GRAN, va_len[i] * GRAN);
    pthread_mutex_unlock(&va_lock);
    long sz = ftell(f); fclose(f);
    fprintf(stderr, "[memdump] wrote %ld bytes\n", sz);
}
