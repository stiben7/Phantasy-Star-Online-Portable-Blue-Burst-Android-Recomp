// iconv for the Android build of newserv. Android's libc iconv knows only the UTF encodings and
// ASCII; newserv also converts ISO-8859-1 and Shift-JIS. Linked into the executable, these
// definitions take the place of libc's. Supported: UTF-8, UTF-16LE, ASCII, ISO-8859-1, SHIFT_JIS
// (single-byte ASCII and half-width katakana, double-byte JIS X 0208 from sjis_table.h).
// Standard iconv behaviour: E2BIG (output full, nothing of that character consumed), EILSEQ
// (invalid input, or a character the target can't hold), EINVAL (input ends inside a character).
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "sjis_table.h"

typedef void *iconv_t;
enum { E_UTF8 = 1, E_UTF16LE, E_ASCII, E_LATIN1, E_SJIS };
typedef struct { int to, from; } Conv;

static int enc_of(const char *n) {
    if (!strcasecmp(n, "UTF-8") || !strcasecmp(n, "UTF8")) return E_UTF8;
    if (!strcasecmp(n, "UTF-16LE")) return E_UTF16LE;
    if (!strcasecmp(n, "ASCII") || !strcasecmp(n, "US-ASCII")) return E_ASCII;
    if (!strcasecmp(n, "ISO-8859-1") || !strcasecmp(n, "LATIN1") || !strcasecmp(n, "ISO8859-1")) return E_LATIN1;
    if (!strcasecmp(n, "SHIFT_JIS") || !strcasecmp(n, "SJIS") || !strcasecmp(n, "SHIFT-JIS")) return E_SJIS;
    return 0;
}

iconv_t iconv_open(const char *to, const char *from) {
    int t = enc_of(to), f = enc_of(from);
    if (!t || !f) { errno = EINVAL; return (iconv_t)-1; }
    Conv *c = malloc(sizeof *c);
    if (!c) { errno = ENOMEM; return (iconv_t)-1; }
    c->to = t; c->from = f;
    return c;
}
int iconv_close(iconv_t cd) { free(cd); return 0; }

static int bsearch16(const unsigned short *keys, size_t n, unsigned key) {
    size_t lo = 0, hi = n;
    while (lo < hi) { size_t m = (lo + hi) / 2; if (keys[m] < key) lo = m + 1; else hi = m; }
    return lo < n && keys[lo] == key ? (int)lo : -1;
}

// Decode one character: >0 = bytes used, 0 = input ends inside it (EINVAL), -1 = invalid (EILSEQ).
static int decode(int e, const unsigned char *p, size_t n, uint32_t *cp) {
    switch (e) {
    case E_ASCII: if (p[0] >= 0x80) return -1; *cp = p[0]; return 1;
    case E_LATIN1: *cp = p[0]; return 1;
    case E_UTF16LE: {
        if (n < 2) return 0;
        uint32_t u = p[0] | (p[1] << 8);
        if (u >= 0xDC00 && u < 0xE000) return -1;
        if (u < 0xD800 || u >= 0xE000) { *cp = u; return 2; }
        if (n < 4) return 0;
        uint32_t l = p[2] | (p[3] << 8);
        if (l < 0xDC00 || l >= 0xE000) return -1;
        *cp = 0x10000 + ((u - 0xD800) << 10) + (l - 0xDC00); return 4;
    }
    case E_UTF8: {
        unsigned c = p[0];
        if (c < 0x80) { *cp = c; return 1; }
        int len = c >= 0xF0 && c < 0xF5 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 && c < 0xE0 ? 2 : 0;
        if (!len || (len == 4 && c >= 0xF5)) return -1;
        if (n < (size_t)len) { for (size_t i = 1; i < n; i++) if ((p[i] & 0xC0) != 0x80) return -1; return 0; }
        uint32_t u = c & (0x7F >> len);
        for (int i = 1; i < len; i++) { if ((p[i] & 0xC0) != 0x80) return -1; u = (u << 6) | (p[i] & 0x3F); }
        if ((len == 3 && u < 0x800) || (len == 4 && (u < 0x10000 || u > 0x10FFFF)) || (u >= 0xD800 && u < 0xE000)) return -1;
        *cp = u; return len;
    }
    case E_SJIS: {
        unsigned c = p[0];
        if (c < 0x80) { *cp = c; return 1; }
        if (c >= 0xA1 && c <= 0xDF) { *cp = 0xFF61 + (c - 0xA1); return 1; }   // half-width katakana
        if (!((c >= 0x81 && c <= 0x9F) || (c >= 0xE0 && c <= 0xFC))) return -1;
        if (n < 2) return 0;
        int i = bsearch16(sjis_dec_code, sizeof sjis_dec_code / sizeof *sjis_dec_code, (c << 8) | p[1]);
        if (i < 0) return -1;
        *cp = sjis_dec_uni[i]; return 2;
    }
    }
    return -1;
}

// Encode one character: >0 = bytes written, 0 = no room (E2BIG), -1 = not representable (EILSEQ).
static int encode(int e, uint32_t u, unsigned char *o, size_t n) {
    unsigned char b[4]; int len;
    switch (e) {
    case E_ASCII: if (u >= 0x80) return -1; b[0] = (unsigned char)u; len = 1; break;
    case E_LATIN1: if (u >= 0x100) return -1; b[0] = (unsigned char)u; len = 1; break;
    case E_UTF16LE:
        if (u < 0x10000) { b[0] = u & 0xFF; b[1] = u >> 8; len = 2; }
        else { uint32_t v = u - 0x10000, h = 0xD800 + (v >> 10), l = 0xDC00 + (v & 0x3FF);
               b[0] = h & 0xFF; b[1] = h >> 8; b[2] = l & 0xFF; b[3] = l >> 8; len = 4; }
        break;
    case E_UTF8:
        if (u < 0x80) { b[0] = (unsigned char)u; len = 1; }
        else if (u < 0x800) { b[0] = 0xC0 | (u >> 6); b[1] = 0x80 | (u & 0x3F); len = 2; }
        else if (u < 0x10000) { b[0] = 0xE0 | (u >> 12); b[1] = 0x80 | ((u >> 6) & 0x3F); b[2] = 0x80 | (u & 0x3F); len = 3; }
        else { b[0] = 0xF0 | (u >> 18); b[1] = 0x80 | ((u >> 12) & 0x3F); b[2] = 0x80 | ((u >> 6) & 0x3F); b[3] = 0x80 | (u & 0x3F); len = 4; }
        break;
    case E_SJIS:
        if (u < 0x80) { b[0] = (unsigned char)u; len = 1; break; }
        if (u >= 0xFF61 && u <= 0xFF9F) { b[0] = (unsigned char)(0xA1 + (u - 0xFF61)); len = 1; break; }
        if (u > 0xFFFF) return -1;
        {
            int i = bsearch16(sjis_enc_uni, sizeof sjis_enc_uni / sizeof *sjis_enc_uni, u);
            if (i < 0) return -1;
            b[0] = sjis_enc_code[i] >> 8; b[1] = sjis_enc_code[i] & 0xFF; len = 2;
        }
        break;
    default: return -1;
    }
    if ((size_t)len > n) return 0;
    memcpy(o, b, (size_t)len);
    return len;
}

size_t iconv(iconv_t cd, char **inbuf, size_t *inleft, char **outbuf, size_t *outleft) {
    Conv *c = cd;
    if (!inbuf || !*inbuf) return 0;   // reset: these encodings carry no state
    while (*inleft) {
        uint32_t u;
        int r = decode(c->from, (const unsigned char *)*inbuf, *inleft, &u);
        if (r == 0) { errno = EINVAL; return (size_t)-1; }
        if (r < 0) { errno = EILSEQ; return (size_t)-1; }
        int w = encode(c->to, u, (unsigned char *)*outbuf, *outleft);
        if (w == 0) { errno = E2BIG; return (size_t)-1; }
        if (w < 0) { errno = EILSEQ; return (size_t)-1; }
        *inbuf += r; *inleft -= (size_t)r;
        *outbuf += w; *outleft -= (size_t)w;
    }
    return 0;
}
