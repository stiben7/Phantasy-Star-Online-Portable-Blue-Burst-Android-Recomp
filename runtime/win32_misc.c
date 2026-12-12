// Small odds and ends: wsprintfA, CryptoAPI (reported unavailable), security descriptors, SNMP,
// shell, winsock helpers that need no sockets.
#include "win32_kernel.h"
#include <stdio.h>
#include <stdlib.h>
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
// snmpapi.dll helpers and inetmib1.dll, the MIB-II extension agent every Windows install has. The
// game walks the interface table (ifType, ifPhysAddress) with GETNEXT until it finds an Ethernet
// interface. Android does not expose the real MAC, so the agent reports one Ethernet interface
// with a random locally administered address, created once and kept in hwaddr.txt in the game folder.
// AsnObjectIdentifier {UINT idLength; UINT *ids} (8 bytes); AsnAny {BYTE asnType; pad; value} (16);
// SnmpVarBind {name; value} (24); SnmpVarBindList {SnmpVarBind *list; UINT len}.
enum { ASN_INTEGER = 0x02, ASN_OCTETSTRING = 0x04, SNMP_GETNEXT = 0xA1, SNMP_ERR_NOSUCHNAME = 2 };
static uint32_t oid_alloc(uint32_t dst, const uint32_t *ids, uint32_t n) {
    uint32_t p = n ? guest_alloc(4 * n) : 0;
    for (uint32_t i = 0; i < n; i++) ST32(p + 4 * i, ids[i]);
    ST32(dst, n); ST32(dst + 4, p);
    return p || !n;
}
static void imp_SnmpUtilOidCpy(Cpu *c) {   // (dst, src) -> SNMPAPI_NOERROR (1) / SNMPAPI_ERROR (0)
    uint32_t n = LD32(ARG(1)), src = LD32(ARG(1) + 4);
    uint32_t ids[128];
    if (n > 128) { W32(EAX, 0); return; }
    for (uint32_t i = 0; i < n; i++) ids[i] = LD32(src + 4 * i);
    W32(EAX, oid_alloc(ARG(0), ids, n));
}
static int oid_ncmp(uint32_t a, uint32_t b, uint32_t n) {
    uint32_t la = LD32(a), lb = LD32(b), pa = LD32(a + 4), pb = LD32(b + 4);
    for (uint32_t i = 0; i < n; i++) {
        if (i >= la || i >= lb) return i >= la && i >= lb ? 0 : i >= la ? -1 : 1;
        uint32_t x = LD32(pa + 4 * i), y = LD32(pb + 4 * i);
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}
static void imp_SnmpUtilOidNCmp(Cpu *c) { W32(EAX, (uint32_t)oid_ncmp(ARG(0), ARG(1), ARG(2))); }
static void free_any(uint32_t v) {
    if (LD8(v) == ASN_OCTETSTRING && LD32(v + 12) && LD32(v + 4)) guest_free(LD32(v + 4));   // dynamic stream
    memset(G + v, 0, 16);
}
static void imp_SnmpUtilVarBindFree(Cpu *c) {
    uint32_t vb = ARG(0);
    if (LD32(vb + 4)) guest_free(LD32(vb + 4));
    ST32(vb, 0); ST32(vb + 4, 0);
    free_any(vb + 8);
}

static uint8_t mib_mac[6];
static void load_mac(void) {
    if (mib_mac[0]) return;
    char path[1200]; snprintf(path, sizeof path, "%s/hwaddr.txt", host_root);
    unsigned m[6];
    FILE *f = fopen(path, "r");
    if (f && fscanf(f, "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) == 6 && (m[0] & 2))
        for (int i = 0; i < 6; i++) mib_mac[i] = (uint8_t)m[i];
    if (f) fclose(f);
    if (mib_mac[0]) return;
    FILE *r = fopen("/dev/urandom", "rb");
    if (!r || fread(mib_mac, 1, 6, r) != 6) for (int i = 0; i < 6; i++) mib_mac[i] = (uint8_t)rand();
    if (r) fclose(r);
    mib_mac[0] = (uint8_t)((mib_mac[0] & 0xFC) | 0x02);   // unicast, locally administered
    if ((f = fopen(path, "w"))) {
        fprintf(f, "%02x:%02x:%02x:%02x:%02x:%02x\n", mib_mac[0], mib_mac[1], mib_mac[2], mib_mac[3], mib_mac[4], mib_mac[5]);
        fclose(f);
    }
}
// The agent's view, in OID order.
static const struct { uint32_t n, ids[12]; int kind; } mib[] = {
    {9, {1, 3, 6, 1, 2, 1, 2, 1, 0}, 0},             // ifNumber.0 = 1
    {11, {1, 3, 6, 1, 2, 1, 2, 2, 1, 1, 1}, 1},      // ifIndex.1 = 1
    {11, {1, 3, 6, 1, 2, 1, 2, 2, 1, 3, 1}, 2},      // ifType.1 = ethernetCsmacd (6)
    {11, {1, 3, 6, 1, 2, 1, 2, 2, 1, 6, 1}, 3},      // ifPhysAddress.1
};
static int oid_cmp_host(uint32_t a, const uint32_t *ids, uint32_t n) {   // guest OID vs host OID
    uint32_t la = LD32(a), pa = LD32(a + 4);
    for (uint32_t i = 0; i < la && i < n; i++) {
        uint32_t x = LD32(pa + 4 * i);
        if (x != ids[i]) return x < ids[i] ? -1 : 1;
    }
    return la < n ? -1 : la > n ? 1 : 0;
}
static void imp_SnmpExtensionInit(Cpu *c) {   // (timeZeroReference, HANDLE *pollForTrapEvent, AsnObjectIdentifier *supportedView)
    load_mac();
    if (ARG(1)) ST32(ARG(1), 0);
    if (ARG(2)) { static const uint32_t view[] = {1, 3, 6, 1, 2, 1}; oid_alloc(ARG(2), view, 6); }
    W32(EAX, 1);
}
static void imp_SnmpExtensionInitEx(Cpu *c) { if (ARG(0)) { ST32(ARG(0), 0); ST32(ARG(0) + 4, 0); } W32(EAX, 0); }
static void imp_SnmpExtensionTrap(Cpu *c) { W32(EAX, 0); }
static void imp_SnmpExtensionQuery(Cpu *c) {   // (requestType, SnmpVarBindList *, AsnInteger *errorStatus, AsnInteger *errorIndex)
    load_mac();
    uint32_t type = ARG(0) & 0xFF, list = LD32(ARG(1)), len = LD32(ARG(1) + 4), status = 0, index = 0;
    for (uint32_t i = 0; i < len && !status; i++) {
        uint32_t vb = list + 24 * i;
        int k = -1;
        for (int e = 0; e < (int)(sizeof mib / sizeof *mib); e++) {
            int d = oid_cmp_host(vb, mib[e].ids, mib[e].n);
            if (type == SNMP_GETNEXT ? d < 0 : d == 0) { k = e; break; }
        }
        if (k < 0) { status = SNMP_ERR_NOSUCHNAME; index = i + 1; break; }
        if (type == SNMP_GETNEXT) { if (LD32(vb + 4)) guest_free(LD32(vb + 4)); oid_alloc(vb, mib[k].ids, mib[k].n); }
        free_any(vb + 8);
        if (mib[k].kind == 3) {
            uint32_t p = guest_alloc(6);
            memcpy(G + p, mib_mac, 6);
            ST8(vb + 8, ASN_OCTETSTRING); ST32(vb + 12, p); ST32(vb + 16, 6); ST32(vb + 20, 1);
        } else {
            ST8(vb + 8, ASN_INTEGER); ST32(vb + 12, mib[k].kind == 2 ? 6u : 1u);
        }
    }
    if (ARG(2)) ST32(ARG(2), status);
    if (ARG(3)) ST32(ARG(3), index);
    W32(EAX, 1);
}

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

const ImportDef misc_imports[] = {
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
    {"SNMPAPI.DLL!SnmpUtilOidCpy", 2, imp_SnmpUtilOidCpy},
    {"SNMPAPI.DLL!SnmpUtilOidNCmp", 3, imp_SnmpUtilOidNCmp},
    {"SNMPAPI.DLL!SnmpUtilVarBindFree", 1, imp_SnmpUtilVarBindFree},
    {"INETMIB1.DLL!SnmpExtensionInit", 3, imp_SnmpExtensionInit},
    {"INETMIB1.DLL!SnmpExtensionInitEx", 1, imp_SnmpExtensionInitEx},
    {"INETMIB1.DLL!SnmpExtensionQuery", 4, imp_SnmpExtensionQuery},
    {"INETMIB1.DLL!SnmpExtensionTrap", 5, imp_SnmpExtensionTrap},
    {"SHELL32.DLL!ShellExecuteA", 6, imp_ShellExecuteA},
    {"WSOCK32.DLL!WSAStartup", 2, imp_WSAStartup},
    {"WSOCK32.DLL!WSACleanup", 0, imp_WSACleanup},
    {"WSOCK32.DLL!htons", 1, imp_htons},
    {"WSOCK32.DLL!inet_addr", 1, imp_inet_addr},
    {0, 0, 0},
};
