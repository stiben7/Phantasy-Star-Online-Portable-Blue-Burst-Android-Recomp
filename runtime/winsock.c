// Winsock 1.1 / 2 on BSD sockets. SOCKET values are host fds + SOCK_BASE.
#define _GNU_SOURCE
#include "win32_kernel.h"
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#define SOCK_BASE 0x10000u
#define INVALID_SOCKET 0xFFFFFFFFu
#define SOCKET_ERROR 0xFFFFFFFFu
#define RET(v) do { W32(EAX, (v)); return; } while (0)
int net_trace;

// Server override: game dir file server.txt (or env PSO_SERVER) holds a host name or IPv4 address.
// The game's "localhost" and every connection to 127.0.0.1 (newserv's redirects) go there instead.
static int server_loaded;
static struct in_addr server_addr;
static int server_override(struct in_addr *out) {
    if (!server_loaded) {
        server_loaded = 1;
        char host[256] = "";
        const char *e = getenv("PSO_SERVER");
        if (e) snprintf(host, sizeof host, "%s", e);
        else {
            char path[600]; snprintf(path, sizeof path, "%s/server.txt", host_root);
            FILE *f = fopen(path, "r");
            if (f) { if (fgets(host, sizeof host, f)) host[strcspn(host, " \r\n\t")] = 0; fclose(f); }
        }
        if (host[0]) {
            struct addrinfo hints, *res = NULL;
            memset(&hints, 0, sizeof hints); hints.ai_family = AF_INET;
            if (!getaddrinfo(host, NULL, &hints, &res) && res) {
                server_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr; freeaddrinfo(res);
                char ip[32]; inet_ntop(AF_INET, &server_addr, ip, sizeof ip);
                fprintf(stderr, "[net] server override %s -> %s\n", host, ip);
            } else fprintf(stderr, "[net] server override %s: cannot resolve\n", host);
        }
    }
    if (!server_addr.s_addr) return 0;
    *out = server_addr;
    return 1;
}

static int fd_of(uint32_t s) { return s >= SOCK_BASE && s < SOCK_BASE + 65536 ? (int)(s - SOCK_BASE) : -1; }
static uint32_t wsa_error(int e) {
    switch (e) {
    case EWOULDBLOCK: case EINPROGRESS: return 10035;   // WSAEWOULDBLOCK
    case EALREADY: return 10037;
    case ENOTSOCK: case EBADF: return 10038;
    case EINVAL: return 10022;
    case EADDRINUSE: return 10048;
    case ENETUNREACH: return 10051;
    case ECONNABORTED: return 10053;
    case ECONNRESET: case EPIPE: return 10054;
    case EISCONN: return 10056;
    case ENOTCONN: return 10057;
    case ETIMEDOUT: return 10060;
    case ECONNREFUSED: return 10061;
    case EHOSTUNREACH: return 10065;
    default: return 10014 + 0 * e;
    }
}
static void fail(Cpu *c) { set_last_error(c, wsa_error(errno)); W32(EAX, SOCKET_ERROR); }

static void imp_WSAGetLastError(Cpu *c) { RET(LD32(R32(FS_BASE) + 0x34)); }
static void imp_socket(Cpu *c) {
    int fd = socket((int)ARG(0), (int)ARG(1), (int)ARG(2));
    if (fd < 0) { set_last_error(c, wsa_error(errno)); RET(INVALID_SOCKET); }
    if (net_trace) fprintf(stderr, "[net] socket(%u, %u, %u) -> %d\n", ARG(0), ARG(1), ARG(2), fd);
    RET(SOCK_BASE + (uint32_t)fd);
}
static void imp_closesocket(Cpu *c) { int fd = fd_of(ARG(0)); if (fd < 0 || close(fd)) fail(c); else RET(0); }
static void imp_shutdown(Cpu *c) { int fd = fd_of(ARG(0)); if (fd < 0 || shutdown(fd, (int)ARG(1))) fail(c); else RET(0); }
volatile int net_local_wait;   // set while a bundled server is running (platform layer)
static void imp_connect(Cpu *c) {
    int fd = fd_of(ARG(0));
    struct sockaddr_in sa; memset(&sa, 0, sizeof sa);
    memcpy(&sa, G + ARG(1), ARG(2) < sizeof sa ? ARG(2) : sizeof sa);
    sa.sin_family = (sa_family_t)LD16(ARG(1));
    if (sa.sin_addr.s_addr == htonl(INADDR_LOOPBACK)) server_override(&sa.sin_addr);
    char ip[32]; inet_ntop(AF_INET, &sa.sin_addr, ip, sizeof ip);
    int r = connect(fd, (struct sockaddr *)&sa, sizeof sa);
    // The bundled server (Android) may still be starting: wait for it rather than fail the login.
    for (int tries = 0; r && errno == ECONNREFUSED && net_local_wait && sa.sin_addr.s_addr == htonl(INADDR_LOOPBACK) && tries < 240; tries++) {
        if (!tries) fprintf(stderr, "[net] %s:%u not listening yet: waiting for the server\n", ip, ntohs(sa.sin_port));
        usleep(250000);
        r = connect(fd, (struct sockaddr *)&sa, sizeof sa);
    }
    fprintf(stderr, "[net] connect %s:%u -> %s\n", ip, ntohs(sa.sin_port), r ? strerror(errno) : "ok");
    if (r) fail(c); else RET(0);
}
static void imp_send(Cpu *c) {
    ssize_t r = send(fd_of(ARG(0)), G + ARG(1), ARG(2), (int)(ARG(3) & 3) | MSG_NOSIGNAL);
    if (r < 0) fail(c); else RET((uint32_t)r);
}
static void imp_recv(Cpu *c) {
    ssize_t r = recv(fd_of(ARG(0)), G + ARG(1), ARG(2), (int)(ARG(3) & 3));
    if (r < 0) fail(c); else RET((uint32_t)r);
}
static void imp_sendto(Cpu *c) {
    struct sockaddr_in sa; memset(&sa, 0, sizeof sa);
    if (ARG(4)) { memcpy(&sa, G + ARG(4), sizeof sa); sa.sin_family = (sa_family_t)LD16(ARG(4)); }
    ssize_t r = sendto(fd_of(ARG(0)), G + ARG(1), ARG(2), (int)(ARG(3) & 3) | MSG_NOSIGNAL, ARG(4) ? (struct sockaddr *)&sa : NULL, ARG(4) ? sizeof sa : 0);
    if (r < 0) fail(c); else RET((uint32_t)r);
}
static void imp_recvfrom(Cpu *c) {
    struct sockaddr_in sa; socklen_t sl = sizeof sa;
    ssize_t r = recvfrom(fd_of(ARG(0)), G + ARG(1), ARG(2), (int)(ARG(3) & 3), (struct sockaddr *)&sa, &sl);
    if (r < 0) { fail(c); return; }
    if (ARG(4)) { memcpy(G + ARG(4), &sa, 16); ST16(ARG(4), AF_INET); }
    if (ARG(5)) ST32(ARG(5), 16);
    RET((uint32_t)r);
}
static void imp_WSASend(Cpu *c) {   // (s, WSABUF *bufs, count, *sent, flags, overlapped, completion)
    struct iovec iov[16];
    uint32_t n = ARG(2) < 16 ? ARG(2) : 16;
    for (uint32_t i = 0; i < n; i++) { iov[i].iov_len = LD32(ARG(1) + 8 * i); iov[i].iov_base = G + LD32(ARG(1) + 8 * i + 4); }
    struct msghdr m; memset(&m, 0, sizeof m); m.msg_iov = iov; m.msg_iovlen = n;
    ssize_t r = sendmsg(fd_of(ARG(0)), &m, MSG_NOSIGNAL);
    if (r < 0) { fail(c); return; }
    if (ARG(3)) ST32(ARG(3), (uint32_t)r);
    RET(0);
}

// socket options: Windows SOL_SOCKET = 0xFFFF with its own option numbers
static int map_opt(uint32_t level, uint32_t opt, int *lv, int *op) {
    if (level == 0xFFFF) {
        *lv = SOL_SOCKET;
        switch (opt) {
        case 0x0004: *op = SO_REUSEADDR; return 1;
        case 0x0008: *op = SO_KEEPALIVE; return 1;
        case 0x0020: *op = SO_BROADCAST; return 1;
        case 0x1001: *op = SO_SNDBUF; return 1;
        case 0x1002: *op = SO_RCVBUF; return 1;
        case 0x1005: *op = SO_SNDTIMEO; return 2;
        case 0x1006: *op = SO_RCVTIMEO; return 2;
        case 0x1007: *op = SO_ERROR; return 1;
        case 0x1008: *op = SO_TYPE; return 1;
        case 0x0080: *op = SO_LINGER; return 3;
        default: return 0;
        }
    }
    *lv = (int)level; *op = (int)opt;   // IPPROTO_TCP / IPPROTO_IP numbers match
    return 1;
}
static void imp_setsockopt(Cpu *c) {
    int lv, op, kind = map_opt(ARG(1), ARG(2), &lv, &op);
    if (!kind) { if (net_trace) fprintf(stderr, "[net] setsockopt %x/%x ignored\n", ARG(1), ARG(2)); RET(0); }
    int r;
    if (kind == 2) { uint32_t ms = LD32(ARG(3)); struct timeval tv = {ms / 1000, (ms % 1000) * 1000}; r = setsockopt(fd_of(ARG(0)), lv, op, &tv, sizeof tv); }
    else if (kind == 3) { struct linger l = {LD16(ARG(3)), LD16(ARG(3) + 2)}; r = setsockopt(fd_of(ARG(0)), lv, op, &l, sizeof l); }
    else { int v = (int)(ARG(4) >= 4 ? LD32(ARG(3)) : *(uint8_t *)(G + ARG(3))); r = setsockopt(fd_of(ARG(0)), lv, op, &v, sizeof v); }
    if (r) fail(c); else RET(0);
}
static void imp_getsockopt(Cpu *c) {
    int lv, op, kind = map_opt(ARG(1), ARG(2), &lv, &op);
    if (kind != 1) { ST32(ARG(3), 0); RET(0); }
    int v = 0; socklen_t l = sizeof v;
    if (getsockopt(fd_of(ARG(0)), lv, op, &v, &l)) { fail(c); return; }
    if (op == SO_ERROR && lv == SOL_SOCKET && v) v = (int)wsa_error(v);
    ST32(ARG(3), (uint32_t)v);
    if (ARG(4)) ST32(ARG(4), 4);
    RET(0);
}

// fd_set: { u_int fd_count; SOCKET fd_array[64]; }
static void imp_select(Cpu *c) {
    uint32_t sets[3] = {ARG(1), ARG(2), ARG(3)};
    struct pollfd pf[192]; uint32_t who[192]; int n = 0;
    for (int k = 0; k < 3; k++) {
        if (!sets[k]) continue;
        uint32_t cnt = LD32(sets[k]);
        for (uint32_t i = 0; i < cnt && i < 64 && n < 192; i++) {
            uint32_t s = LD32(sets[k] + 4 + 4 * i);
            pf[n].fd = fd_of(s); pf[n].events = (short)(k == 0 ? POLLIN : k == 1 ? POLLOUT : POLLPRI); pf[n].revents = 0;
            who[n++] = (uint32_t)k << 24 | i;
        }
    }
    int ms = -1;
    if (ARG(4)) ms = (int)(LD32(ARG(4)) * 1000 + LD32(ARG(4) + 4) / 1000);
    int r = poll(pf, (nfds_t)n, ms);
    if (r < 0) { fail(c); return; }
    uint32_t out[3][64], on[3] = {0, 0, 0}, total = 0;
    for (int j = 0; j < n; j++) {
        int k = (int)(who[j] >> 24);
        short want = k == 0 ? (POLLIN | POLLHUP | POLLERR) : k == 1 ? (POLLOUT | POLLERR | POLLHUP) : POLLPRI;
        if (pf[j].revents & want) { out[k][on[k]++] = LD32(sets[k] + 4 + 4 * (who[j] & 0xFFFFFF)); total++; }
    }
    for (int k = 0; k < 3; k++) {
        if (!sets[k]) continue;
        ST32(sets[k], on[k]);
        for (uint32_t i = 0; i < on[k]; i++) ST32(sets[k] + 4 + 4 * i, out[k][i]);
    }
    RET(total);
}
static void imp_WSAFDIsSet(Cpu *c) {
    uint32_t set = ARG(1), cnt = LD32(set);
    for (uint32_t i = 0; i < cnt && i < 64; i++) if (LD32(set + 4 + 4 * i) == ARG(0)) RET(1);
    RET(0);
}

// hostent kept per call site in guest memory: {h_name, h_aliases, h_addrtype:16, h_length:16, h_addr_list}
static void imp_gethostbyname(Cpu *c) {
    static uint32_t he;
    if (!he) he = guest_alloc(256);
    const char *name = GSTR(ARG(0));
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints); hints.ai_family = AF_INET;
    struct in_addr ov;
    uint32_t addr;
    if (!strcasecmp(name, "localhost") && server_override(&ov)) addr = ov.s_addr;
    else {
        int r = getaddrinfo(name, NULL, &hints, &res);
        if (r || !res) { fprintf(stderr, "[net] gethostbyname(%s) failed\n", name); set_last_error(c, 11001); RET(0); }
        addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr;
        freeaddrinfo(res);
    }
    snprintf(GSTR(he + 64), 128, "%s", name);
    ST32(he + 40, addr);                 // the address
    ST32(he + 48, he + 40); ST32(he + 52, 0);   // h_addr_list
    ST32(he + 56, 0);                    // h_aliases (empty)
    ST32(he, he + 64); ST32(he + 4, he + 56); ST16(he + 8, AF_INET); ST16(he + 10, 4); ST32(he + 12, he + 48);
    char ip[32]; inet_ntop(AF_INET, &addr, ip, sizeof ip);
    fprintf(stderr, "[net] gethostbyname(%s) -> %s\n", name, ip);
    RET(he);
}
static void imp_gethostbyaddr(Cpu *c) { set_last_error(c, 11004); RET(0); }

const ImportDef winsock_imports[] = {
    {"WSOCK32.DLL!WSAGetLastError", 0, imp_WSAGetLastError},
    {"WSOCK32.DLL!socket", 3, imp_socket},
    {"WSOCK32.DLL!closesocket", 1, imp_closesocket},
    {"WSOCK32.DLL!shutdown", 2, imp_shutdown},
    {"WSOCK32.DLL!connect", 3, imp_connect},
    {"WSOCK32.DLL!send", 4, imp_send},
    {"WSOCK32.DLL!recv", 4, imp_recv},
    {"WSOCK32.DLL!sendto", 6, imp_sendto},
    {"WSOCK32.DLL!recvfrom", 6, imp_recvfrom},
    {"WSOCK32.DLL!setsockopt", 5, imp_setsockopt},
    {"WSOCK32.DLL!getsockopt", 5, imp_getsockopt},
    {"WSOCK32.DLL!select", 5, imp_select},
    {"WSOCK32.DLL!__WSAFDIsSet", 2, imp_WSAFDIsSet},
    {"WSOCK32.DLL!gethostbyname", 1, imp_gethostbyname},
    {"WSOCK32.DLL!gethostbyaddr", 3, imp_gethostbyaddr},
    {"WS2_32.DLL!WSASend", 7, imp_WSASend},
    {0, 0, 0},
};
