// Small odds and ends: wsprintfA, CryptoAPI (reported unavailable), security descriptors, SNMP,
// shell, winsock helpers that need no sockets.
#include "win32_kernel.h"
#include <stdio.h>
#include <string.h>

// ---- wsprintfA (cdecl, varargs on the guest stack) ----------------------------------------------
// Windows' wsprintf: %[-][#][0][width][.prec][l|h]{c,C,d,i,s,S,u,x,X}; no floating point.
static void imp_wsprintfA(Cpu *c) {
    uint32_t out = ARG(0);
    const char *f = GSTR(ARG(1));
    int ai = 2;
    char buf[1025]; size_t n = 0;
    while (*f && n < 1024) {
        if (*f != '%') { buf[n++] = *f++; continue; }
        f++;
        if (*f == '%') { buf[n++] = *f++; continue; }
        char spec[32]; size_t sl = 0; spec[sl++] = '%';
        while (*f && strchr("-#0", *f) && sl < 20) spec[sl++] = *f++;
        while (*f >= '0' && *f <= '9' && sl < 24) spec[sl++] = *f++;
        if (*f == '.') { spec[sl++] = *f++; while (*f >= '0' && *f <= '9' && sl < 28) spec[sl++] = *f++; }
        int wide = 0;
        if (*f == 'l' || *f == 'h') { wide = *f == 'l'; f++; }
        char conv = *f ? *f++ : 0;
        char tmp[1100];
        switch (conv) {
        case 'd': case 'i': spec[sl++] = 'd'; spec[sl] = 0; snprintf(tmp, sizeof tmp, spec, (int32_t)ARG(ai++)); break;
        case 'u': case 'x': case 'X': spec[sl++] = conv; spec[sl] = 0; snprintf(tmp, sizeof tmp, spec, ARG(ai++)); break;
        case 'c': case 'C': spec[sl++] = 'c'; spec[sl] = 0; snprintf(tmp, sizeof tmp, spec, (int)(ARG(ai++) & 0xFF)); break;
        case 's': case 'S': {
            uint32_t p = ARG(ai++);
            char s[1024] = "(null)";
            if (p && (wide || conv == 'S')) { int i = 0; for (const uint16_t *w = GW(p); *w && i < 1023; w++) s[i++] = (char)*w; s[i] = 0; }
            else if (p) snprintf(s, sizeof s, "%s", GSTR(p));
            spec[sl++] = 's'; spec[sl] = 0; snprintf(tmp, sizeof tmp, spec, s);
            break;
        }
        default: tmp[0] = 0; break;
        }
        for (char *t = tmp; *t && n < 1024; t++) buf[n++] = *t;
    }
    buf[n] = 0;
    memcpy(GSTR(out), buf, n + 1);
    W32(EAX, (uint32_t)n);
}

// ---- CryptoAPI: no provider. Callers see the same failure as on a PC without one. ------------------
static void crypt_fail(Cpu *c) {
    static int once;
    if (!once++) fprintf(stderr, "[crypt] CryptoAPI call refused (no provider)\n");
    set_last_error(c, 0x80090017u);   // NTE_PROV_TYPE_NOT_DEF
    W32(EAX, 0);
}
static void imp_CryptAcquireContextA(Cpu *c) { if (ARG(0)) ST32(ARG(0), 0); crypt_fail(c); }

// ---- security descriptors (no security model: accept) --------------------------------------------
static void imp_InitializeSecurityDescriptor(Cpu *c) { memset(G + ARG(0), 0, 20); ST8(ARG(0), 1); W32(EAX, 1); }
static void imp_SetSecurityDescriptorDacl(Cpu *c) { W32(EAX, 1); }

// ---- SNMP (used to read the network adapter's MAC address) --------------------------------------
static void imp_Snmp_fail(Cpu *c) { W32(EAX, 0); }
static void imp_SnmpUtilVarBindFree(Cpu *c) {}

// ---- shell ---------------------------------------------------------------------------------
static void imp_ShellExecuteA(Cpu *c) {
    fprintf(stderr, "[shell] ShellExecuteA(%s, %s) ignored\n", ARG(1) ? GSTR(ARG(1)) : "", ARG(2) ? GSTR(ARG(2)) : "");
    W32(EAX, 2);   // <= 32 means failure (file not found)
}

// ---- winsock helpers -------------------------------------------------------------------------
static void imp_WSAStartup(Cpu *c) {
    uint32_t d = ARG(1);
    memset(G + d, 0, 400);
    ST16(d, ARG(0) & 0xFFFF); ST16(d + 2, 0x0202);
    snprintf(GSTR(d + 4), 257, "WinSock 2.0");
    snprintf(GSTR(d + 261), 129, "Running");
    ST16(d + 390, 32767);
    W32(EAX, 0);
}
static void imp_WSACleanup(Cpu *c) { W32(EAX, 0); }
static void imp_htons(Cpu *c) { uint16_t v = (uint16_t)ARG(0); W32(EAX, (uint16_t)((v >> 8) | (v << 8))); }
static void imp_inet_addr(Cpu *c) {
    unsigned a, b, d, e;
    if (sscanf(GSTR(ARG(0)), "%u.%u.%u.%u", &a, &b, &d, &e) != 4 || a > 255 || b > 255 || d > 255 || e > 255) { W32(EAX, 0xFFFFFFFFu); return; }
    W32(EAX, a | b << 8 | d << 16 | e << 24);
}

// ---- DirectSound: no device yet (sound is a later milestone) ----------------------------------
static void imp_DirectSoundCreate(Cpu *c) {
    fprintf(stderr, "[dsound] DirectSoundCreate -> DSERR_NODRIVER (no sound yet)\n");
    if (ARG(1)) ST32(ARG(1), 0);
    W32(EAX, 0x88780078u);
}

const ImportDef misc_imports[] = {
    {"DSOUND.DLL!DirectSoundCreate", 3, imp_DirectSoundCreate},
    {"USER32.DLL!wsprintfA", -1, imp_wsprintfA},
    {"ADVAPI32.DLL!CryptAcquireContextA", 5, imp_CryptAcquireContextA},
    {"ADVAPI32.DLL!CryptCreateHash", 5, crypt_fail},
    {"ADVAPI32.DLL!CryptDeriveKey", 5, crypt_fail},
    {"ADVAPI32.DLL!CryptDestroyHash", 1, crypt_fail},
    {"ADVAPI32.DLL!CryptDestroyKey", 1, crypt_fail},
    {"ADVAPI32.DLL!CryptEncrypt", 7, crypt_fail},
    {"ADVAPI32.DLL!CryptGetHashParam", 5, crypt_fail},
    {"ADVAPI32.DLL!CryptHashData", 4, crypt_fail},
    {"ADVAPI32.DLL!CryptImportKey", 6, crypt_fail},
    {"ADVAPI32.DLL!CryptReleaseContext", 2, crypt_fail},
    {"ADVAPI32.DLL!CryptVerifySignatureA", 6, crypt_fail},
    {"ADVAPI32.DLL!InitializeSecurityDescriptor", 2, imp_InitializeSecurityDescriptor},
    {"ADVAPI32.DLL!SetSecurityDescriptorDacl", 4, imp_SetSecurityDescriptorDacl},
    {"SNMPAPI.DLL!SnmpUtilOidCpy", 2, imp_Snmp_fail},
    {"SNMPAPI.DLL!SnmpUtilOidNCmp", 3, imp_Snmp_fail},
    {"SNMPAPI.DLL!SnmpUtilVarBindFree", 1, imp_SnmpUtilVarBindFree},
    {"SHELL32.DLL!ShellExecuteA", 6, imp_ShellExecuteA},
    {"WSOCK32.DLL!WSAStartup", 2, imp_WSAStartup},
    {"WSOCK32.DLL!WSACleanup", 0, imp_WSACleanup},
    {"WSOCK32.DLL!htons", 1, imp_htons},
    {"WSOCK32.DLL!inet_addr", 1, imp_inet_addr},
    {0, 0, 0},
};
