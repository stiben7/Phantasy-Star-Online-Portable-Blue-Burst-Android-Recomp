// Win32 API implementations (the start of the HAL). Entries with fn == NULL are logged stubs.
#include "win32_kernel.h"
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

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

// ---- registry: one flat value store (keys are ignored), saved as host_root/registry.txt --------
// line format: name<TAB>type<TAB>hex bytes
typedef struct { char name[128]; uint32_t type, len; uint8_t data[512]; } RegValue;
static RegValue reg[256];
static int nreg, reg_loaded;
static pthread_mutex_t reg_lock = PTHREAD_MUTEX_INITIALIZER;
static void reg_path(char *p, size_t n) { snprintf(p, n, "%s/registry.txt", host_root); }
static void reg_load(void) {
    if (reg_loaded) return;
    reg_loaded = 1;
    char p[1200]; reg_path(p, sizeof p);
    FILE *f = fopen(p, "r");
    char line[2048];
    while (f && fgets(line, sizeof line, f) && nreg < 256) {
        RegValue *v = &reg[nreg];
        char hex[1100] = "";
        if (sscanf(line, "%127[^\t]\t%u\t%1099s", v->name, &v->type, hex) < 2) continue;
        v->len = 0;
        for (char *h = hex; h[0] && h[1] && v->len < sizeof v->data; h += 2) { unsigned b; sscanf(h, "%2x", &b); v->data[v->len++] = (uint8_t)b; }
        nreg++;
    }
    if (f) fclose(f);
    // "Remember login": the Ephinea launcher sets ACCOUNT_CHECK=1, which makes the game keep ACCOUNT
    // and an encrypted PASSWORD instead of blanking them after each login. Default it on
    // (PSO_REMEMBER_LOGIN=0 leaves it unset).
    const char *rl = getenv("PSO_REMEMBER_LOGIN");
    int have = 0;
    for (int i = 0; i < nreg; i++) if (!strcasecmp(reg[i].name, "ACCOUNT_CHECK")) have = 1;
    if (!have && (!rl || atoi(rl)) && nreg < 256) {
        RegValue *v = &reg[nreg++];
        snprintf(v->name, sizeof v->name, "ACCOUNT_CHECK"); v->type = 4; v->len = 4;   // REG_DWORD 1
        v->data[0] = 1; v->data[1] = v->data[2] = v->data[3] = 0;
    }
}
static void reg_save(void) {
    char p[1200]; reg_path(p, sizeof p);
    FILE *f = fopen(p, "w");
    if (!f) { remove(p); f = fopen(p, "w"); }   // e.g. a copy pushed by adb that the app may not write
    if (!f) { fprintf(stderr, "[reg] cannot save %s\n", p); return; }
    for (int i = 0; i < nreg; i++) {
        fprintf(f, "%s\t%u\t", reg[i].name, reg[i].type);
        for (uint32_t k = 0; k < reg[i].len; k++) fprintf(f, "%02x", reg[i].data[k]);
        fprintf(f, "\n");
    }
    fclose(f);
}
static RegValue *reg_find(const char *name) {
    for (int i = 0; i < nreg; i++) if (!strcasecmp(reg[i].name, name)) return &reg[i];
    return NULL;
}
static void imp_RegOpenKey(Cpu *c) { ST32(ARG(2), 0x80001000u); W32(EAX, 0); }                 // RegOpenKeyA / RegCreateKeyA
static void imp_RegOpenKeyExA(Cpu *c) { ST32(ARG(4), 0x80001000u); W32(EAX, 0); }
static void imp_RegCreateKeyExA(Cpu *c) { ST32(ARG(7), 0x80001000u); if (ARG(8)) ST32(ARG(8), 2); W32(EAX, 0); }
static void imp_RegCloseKey(Cpu *c) { W32(EAX, 0); }
static void imp_RegQueryValueExA(Cpu *c) {   // (hKey, name, reserved, *type, data, *cbData)
    pthread_mutex_lock(&reg_lock); reg_load();
    const char *name = ARG(1) ? GSTR(ARG(1)) : "";
    RegValue *v = reg_find(name);
    uint32_t r = 2;
    if (v) {
        if (ARG(3)) ST32(ARG(3), v->type);
        if (ARG(4) && ARG(5) && LD32(ARG(5)) < v->len) r = 234;            // ERROR_MORE_DATA
        else { if (ARG(4)) memcpy(G + ARG(4), v->data, v->len); r = 0; }
        if (ARG(5)) ST32(ARG(5), v->len);
    }
    pthread_mutex_unlock(&reg_lock);
    fprintf(stderr, "[reg] query %s -> %s\n", name, r ? "missing" : "found");
    W32(EAX, r);
}
static void imp_RegSetValueExA(Cpu *c) {     // (hKey, name, reserved, type, data, cbData)
    pthread_mutex_lock(&reg_lock); reg_load();
    const char *name = ARG(1) ? GSTR(ARG(1)) : "";
    RegValue *v = reg_find(name);
    if (!v && nreg < 256) { v = &reg[nreg++]; snprintf(v->name, sizeof v->name, "%s", name); }
    if (v) {
        v->type = ARG(3); v->len = ARG(5) < sizeof v->data ? ARG(5) : sizeof v->data;
        memcpy(v->data, G + ARG(4), v->len);
        reg_save();
    }
    pthread_mutex_unlock(&reg_lock);
    W32(EAX, 0);
}
static void imp_RegDeleteValueA(Cpu *c) {
    pthread_mutex_lock(&reg_lock); reg_load();
    RegValue *v = reg_find(GSTR(ARG(1)));
    if (v) { *v = reg[--nreg]; reg_save(); }
    pthread_mutex_unlock(&reg_lock);
    W32(EAX, v ? 0 : 2);
}
static void imp_RegEnumValueA(Cpu *c) { W32(EAX, 259); }   // ERROR_NO_MORE_ITEMS
static void imp_GetUserNameA(Cpu *c) { snprintf(GSTR(ARG(0)), 8, "player"); ST32(ARG(1), 7); W32(EAX, 1); }

// ---- user32 basics ------------------------------------------------------------------------
static void imp_MessageBoxA(Cpu *c) {
    fprintf(stderr, "[MessageBox] %s: %s\n", ARG(2) ? GSTR(ARG(2)) : "", ARG(1) ? GSTR(ARG(1)) : "");
    W32(EAX, 1);   // IDOK
}
static void imp_MessageBoxW(Cpu *c) {
    char t[512]; int i = 0;
    for (const uint16_t *w = GW(ARG(1)); ARG(1) && *w && i < 511; w++) t[i++] = (char)(*w < 128 ? *w : '?');
    t[i] = 0;
    fprintf(stderr, "[MessageBoxW] %s\n", t);
    W32(EAX, 1);
}

void imp_ImmGetContext(Cpu *c);   // win32_user.c
const ImportDef win32_imports[] = {
    {"ADVAPI32.DLL!RegOpenKeyA", 3, imp_RegOpenKey},
    {"ADVAPI32.DLL!RegCreateKeyA", 3, imp_RegOpenKey},
    {"ADVAPI32.DLL!RegOpenKeyExA", 5, imp_RegOpenKeyExA},
    {"ADVAPI32.DLL!RegCreateKeyExA", 9, imp_RegCreateKeyExA},
    {"ADVAPI32.DLL!RegCloseKey", 1, imp_RegCloseKey},
    {"ADVAPI32.DLL!RegQueryValueExA", 6, imp_RegQueryValueExA},
    {"ADVAPI32.DLL!RegSetValueExA", 6, imp_RegSetValueExA},
    {"ADVAPI32.DLL!RegDeleteValueA", 2, imp_RegDeleteValueA},
    {"ADVAPI32.DLL!RegEnumValueA", 8, imp_RegEnumValueA},
    {"ADVAPI32.DLL!GetUserNameA", 2, imp_GetUserNameA},
    {"USER32.DLL!MessageBoxA", 4, imp_MessageBoxA},
    {"USER32.DLL!MessageBoxW", 4, imp_MessageBoxW},
    {"KERNEL32.DLL!InterlockedExchange", 2, imp_InterlockedExchange},
    {"KERNEL32.DLL!InterlockedIncrement", 1, imp_InterlockedIncrement},
    {"KERNEL32.DLL!InterlockedDecrement", 1, imp_InterlockedDecrement},
    {"KERNEL32.DLL!InterlockedExchangeAdd", 2, imp_InterlockedExchangeAdd},
    {"KERNEL32.DLL!InterlockedCompareExchange", 3, imp_InterlockedCompareExchange},
    {"KERNEL32.DLL!VirtualQuery", 3, imp_VirtualQuery},
    {"IMM32.DLL!ImmGetContext", 1, imp_ImmGetContext},
    {"IMM32.DLL!ImmAssociateContext", 2, 0},
    {"IMM32.DLL!ImmIsIME", 1, 0},
    {0, 0, 0},
};
