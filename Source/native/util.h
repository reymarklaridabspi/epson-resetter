#ifndef ERP_UTIL_H
#define ERP_UTIL_H
/* Small helpers shared by erp.c (the local server) and collect.c (the headless collector). Header-only, UTF-8 everywhere. */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef APP_WINDOWS
extern int _vsnprintf(char *, size_t, const char *, va_list);
#define VSN _vsnprintf
#define SEP "\\"
#else
#include <stdio.h>
#define VSN vsnprintf
#define SEP "/"
#endif

static inline void cpy(char *d, size_t cap, const char *s) { size_t n = strlen(s); if (n >= cap) n = cap - 1; memcpy(d, s, n); d[n] = 0; }
static inline int join(char *d, size_t cap, const char *a, const char *b) {
    size_t x = strlen(a), y = strlen(b);
    if (x + y + 2 > cap) { d[0] = 0; return 0; }
    memcpy(d, a, x); memcpy(d + x, SEP, 1); memcpy(d + x + 1, b, y + 1); return 1;
}
static inline int fmt(char *d, size_t cap, const char *f, ...) {
    va_list ap; va_start(ap, f); int n = VSN(d, cap, f, ap); va_end(ap); d[cap - 1] = 0; return n;
}
static inline int ieq(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return 0;
    }
    return 1;
}
static inline const char *find(const char *h, size_t hn, const char *nd) {
    size_t n = strlen(nd);
    if (!n || hn < n) return NULL;
    for (size_t i = 0; i + n <= hn; i++) if (h[i] == nd[0] && !memcmp(h + i, nd, n)) return h + i;
    return NULL;
}

typedef struct { char *p; size_t n, cap; } Buf;
static inline int b_add(Buf *b, const void *d, size_t n) {
    if (b->n + n + 1 > b->cap) {
        size_t c = b->cap ? b->cap : 1024; while (c < b->n + n + 1) c *= 2;
        char *m = realloc(b->p, c); if (!m) return 0; b->p = m; b->cap = c;
    }
    memcpy(b->p + b->n, d, n); b->n += n; b->p[b->n] = 0; return 1;
}
static inline int b_str(Buf *b, const char *s) { return b_add(b, s, strlen(s)); }
/* Length of the valid UTF-8 sequence at s[i] (1 for ASCII), or 0 if the byte is not valid UTF-8. */
static inline size_t utf8_seq(const unsigned char *s, size_t i, size_t n) {
    unsigned char c = s[i];
    if (c < 0x80) return 1;
    size_t len = (c >= 0xC2 && c <= 0xDF) ? 2 : (c >= 0xE0 && c <= 0xEF) ? 3 : (c >= 0xF0 && c <= 0xF4) ? 4 : 0;
    if (!len || i + len > n) return 0;
    for (size_t k = 1; k < len; k++) if ((s[i + k] & 0xC0) != 0x80) return 0;
    if (c == 0xE0 && s[i + 1] < 0xA0) return 0;
    if (c == 0xED && s[i + 1] > 0x9F) return 0;
    if (c == 0xF0 && s[i + 1] < 0x90) return 0;
    if (c == 0xF4 && s[i + 1] > 0x8F) return 0;
    return len;
}
static inline void utf8_clean(char *s, size_t n) {                    /* in place: bytes that are not UTF-8 become '?' */
    for (size_t i = 0; i < n;) { size_t k = utf8_seq((const unsigned char *)s, i, n); if (!k) { s[i++] = '?'; } else i += k; }
}
static inline void b_json(Buf *b, const char *s, size_t n) {         /* JSON string body (no quotes); output is always valid UTF-8 */
    static const char hex[] = "0123456789abcdef";
    size_t i = 0;
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        if (c >= 0x80) {
            size_t k = utf8_seq((const unsigned char *)s, i, n);
            if (k) { b_add(b, s + i, k); i += k; } else { b_add(b, "\\ufffd", 6); i++; }     /* U+FFFD */
            continue;
        }
        if (c == '"' || c == '\\') { char t[2] = {'\\', (char)c}; b_add(b, t, 2); }
        else if (c == '\n') b_add(b, "\\n", 2);
        else if (c == '\r') b_add(b, "\\r", 2);
        else if (c == '\t') b_add(b, "\\t", 2);
        else if (c < 0x20 || c == 0x7f) { char t[6] = {'\\', 'u', '0', '0', hex[c >> 4], hex[c & 15]}; b_add(b, t, 6); }
        else b_add(b, s + i, 1);
        i++;
    }
}


/* ---- addresses and paths ---- */
static inline int ip_ok(const char *s) {
    int dots = 0, digits = 0, val = 0;
    for (const char *p = s;; p++) {
        if (*p >= '0' && *p <= '9') { val = val * 10 + (*p - '0'); if (++digits > 3 || val > 255) return 0; }
        else if (*p == '.' || !*p) {
            if (!digits) return 0;
            if (*p == '.') { dots++; digits = 0; val = 0; } else break;
        } else return 0;
    }
    return dots == 3;
}
static inline int parse_ip32(const char *s, uint32_t *o) {
    if (!ip_ok(s)) return 0;
    uint32_t v = 0; const char *p = s;
    for (int i = 0; i < 4; i++) { unsigned x = 0; while (*p >= '0' && *p <= '9') x = x * 10 + (unsigned)(*p++ - '0'); v = v << 8 | x; if (*p == '.') p++; }
    *o = v; return 1;
}
/* Which addresses may be probed. allow_loop is a test hook only (127.x, so a fake agent on this PC can be scanned). */
static inline int addr_usable(uint32_t a, int allow_loop) { unsigned top = a >> 24; if (!top || top >= 224) return 0; if (top == 127 && !allow_loop) return 0; return 1; }
static inline void ip_text(uint32_t a, char *o, size_t cap) { fmt(o, cap, "%u.%u.%u.%u", (unsigned)(a >> 24), (unsigned)(a >> 16 & 255), (unsigned)(a >> 8 & 255), (unsigned)(a & 255)); }
/* A folder the user typed (shared folder setting): absolute, no wildcards/quotes/pipes, no ".." parts. */
static inline int path_ok(const char *s) {
    size_t n = strlen(s); if (n < 3 || n > 240) return 0;
#ifdef APP_WINDOWS
    int abs = ((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')) && s[1] == ':' && (s[2] == '\\' || s[2] == '/');
    if (s[0] == '\\' && s[1] == '\\' && n > 3) abs = 1;
#else
    int abs = s[0] == '/';
#endif
    if (!abs) return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == 0x7f || c == '"' || c == '|' || c == '<' || c == '>' || c == '*' || c == '?') return 0;
        if (c == '.' && s[i + 1] == '.' && (i == 0 || s[i - 1] == '\\' || s[i - 1] == '/') && (s[i + 2] == 0 || s[i + 2] == '\\' || s[i + 2] == '/')) return 0;
    }
    return 1;
}
#endif
