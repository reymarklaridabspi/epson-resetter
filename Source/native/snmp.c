/* SNMP v1/v2c GET encode/decode. No I/O, no allocation. Every length is bounds-checked. */
#include "snmp.h"
#include <string.h>

int snmp_community_ok(const char *c) {
    size_t n = strlen(c);
    if (n < 1 || n > 32) return 0;
    for (size_t i = 0; i < n; i++) { unsigned char x = (unsigned char)c[i]; if (x < 0x21 || x > 0x7e || x == '"' || x == '\\') return 0; }
    return 1;
}

/* ---- encoding: small TLV pieces assembled bottom-up (the packet is a few dozen bytes) ---- */
static size_t tlv(unsigned char *d, size_t cap, unsigned tag, const unsigned char *c, size_t cl) {
    size_t h = cl < 128 ? 2 : cl < 256 ? 3 : 4;
    if (cl > 0xffff || h + cl > cap) return 0;
    d[0] = (unsigned char)tag;
    if (cl < 128) d[1] = (unsigned char)cl;
    else if (cl < 256) { d[1] = 0x81; d[2] = (unsigned char)cl; }
    else { d[1] = 0x82; d[2] = (unsigned char)(cl >> 8); d[3] = (unsigned char)cl; }
    memmove(d + h, c, cl);                    /* memmove: callers may build in place */
    return h + cl;
}
static size_t enc_int(unsigned char *d, size_t cap, int32_t v) {      /* minimal two's complement INTEGER */
    unsigned char t[5]; int n = 0; int64_t x = v;
    for (;;) { t[n++] = (unsigned char)(x & 255); x >>= 8; if ((x == 0 && !(t[n - 1] & 0x80)) || (x == -1 && (t[n - 1] & 0x80))) break; }
    unsigned char r[5]; for (int i = 0; i < n; i++) r[i] = t[n - 1 - i];
    return tlv(d, cap, 0x02, r, (size_t)n);
}
static size_t enc_oid(unsigned char *d, size_t cap, const char *s) {  /* dotted text -> OBJECT IDENTIFIER TLV */
    uint32_t arc[40]; int n = 0; const char *p = s;
    while (*p) {
        if (n >= 40 || *p < '0' || *p > '9') return 0;
        uint32_t v = 0; int dg = 0;
        while (*p >= '0' && *p <= '9') { v = v * 10 + (uint32_t)(*p++ - '0'); if (++dg > 9) return 0; }
        arc[n++] = v;
        if (*p == '.') { p++; if (!*p) return 0; } else if (*p) return 0;
    }
    if (n < 2 || arc[0] > 2 || (arc[0] < 2 && arc[1] > 39)) return 0;
    unsigned char b[128]; size_t k = 0;
    for (int i = 1; i < n; i++) {
        uint32_t v = i == 1 ? arc[0] * 40 + arc[1] : arc[i]; unsigned char grp[5]; int g = 0;
        do { grp[g++] = (unsigned char)(v & 0x7f); v >>= 7; } while (v);
        if (k + (size_t)g > sizeof b) return 0;
        while (g) { g--; b[k++] = (unsigned char)(grp[g] | (g ? 0x80 : 0)); }
    }
    return tlv(d, cap, 0x06, b, k);
}

size_t snmp_build_get(unsigned char *out, size_t cap, const char *community, int version, int32_t rid, const char *oid) {
    unsigned char a[256], b[256], c[320], e[400]; size_t la, lb, lc, le, n;
    if (!snmp_community_ok(community) || (version != 0 && version != 1)) return 0;
    la = enc_oid(a, sizeof a, oid); if (!la) return 0;
    if (la + 2 > sizeof a) return 0;
    a[la++] = 0x05; a[la++] = 0x00;                                                  /* value: NULL */
    lb = tlv(b, sizeof b, 0x30, a, la); if (!lb) return 0;                          /* VarBind */
    la = tlv(a, sizeof a, 0x30, b, lb); if (!la) return 0;                          /* VarBindList */
    lc = enc_int(c, sizeof c, rid); if (!lc) return 0;                              /* request-id */
    n = enc_int(c + lc, sizeof c - lc, 0); if (!n) return 0; lc += n;               /* error-status */
    n = enc_int(c + lc, sizeof c - lc, 0); if (!n) return 0; lc += n;               /* error-index */
    if (lc + la > sizeof c) return 0;
    memcpy(c + lc, a, la); lc += la;
    lb = tlv(b, sizeof b, 0xa0, c, lc); if (!lb) return 0;                          /* GetRequest-PDU */
    le = enc_int(e, sizeof e, version); if (!le) return 0;
    n = tlv(e + le, sizeof e - le, 0x04, (const unsigned char *)community, strlen(community)); if (!n) return 0; le += n;
    if (le + lb > sizeof e) return 0;
    memcpy(e + le, b, lb); le += lb;
    n = tlv(c, sizeof c, 0x30, e, le); if (!n || n > cap) return 0;
    memcpy(out, c, n); return n;
}

/* ---- decoding ---- */
typedef struct { const unsigned char *p; size_t n, pos; } Rd;
static int rd_tlv(Rd *r, unsigned *tag, const unsigned char **c, size_t *cl) {
    if (r->pos >= r->n) return 0;
    unsigned t = r->p[r->pos++]; if ((t & 0x1f) == 0x1f) return 0;                 /* multi-byte tags: never used here */
    if (r->pos >= r->n) return 0;
    unsigned b = r->p[r->pos++]; size_t len;
    if (b < 0x80) len = b;
    else if (b == 0x81) { if (r->pos + 1 > r->n) return 0; len = r->p[r->pos++]; }
    else if (b == 0x82) { if (r->pos + 2 > r->n) return 0; len = (size_t)r->p[r->pos] << 8 | r->p[r->pos + 1]; r->pos += 2; }
    else return 0;                                                                  /* indefinite / huge lengths refused */
    if (len > r->n - r->pos) return 0;
    *tag = t; *c = r->p + r->pos; *cl = len; r->pos += len; return 1;
}
static int dec_num(const unsigned char *c, size_t cl, int is_unsigned, long long *out) {
    if (cl < 1 || cl > 9) return 0;
    if (cl == 9 && c[0] != 0) return 0;
    uint64_t u = 0; for (size_t i = 0; i < cl; i++) u = (u << 8) | c[i];
    if (is_unsigned) { if (u > 0x7fffffffffffffffull) return 0; *out = (long long)u; return 1; }
    if (cl > 8) return 0;
    if (c[0] & 0x80) for (size_t i = cl; i < 8; i++) u |= 0xffull << (8 * i);     /* sign-extend */
    *out = (long long)u; return 1;
}
static int rd_int(Rd *r, long long *v) {
    unsigned t; const unsigned char *c; size_t cl;
    return rd_tlv(r, &t, &c, &cl) && t == 0x02 && dec_num(c, cl, 0, v);
}

int snmp_parse_response(const unsigned char *p, size_t n, int32_t rid, SnmpVal *v) {
    Rd top = {p, n, 0}, m, pdu, vbl, vb; unsigned t; const unsigned char *c; size_t cl; long long x;
    memset(v, 0, sizeof *v);
    if (!rd_tlv(&top, &t, &c, &cl) || t != 0x30) return 0;
    m = (Rd){c, cl, 0};
    if (!rd_int(&m, &x) || (x != 0 && x != 1)) return 0;                            /* version */
    if (!rd_tlv(&m, &t, &c, &cl) || t != 0x04) return 0;                            /* community (not checked: agent may echo or not) */
    if (!rd_tlv(&m, &t, &c, &cl) || t != 0xa2) return 0;                            /* GetResponse-PDU */
    pdu = (Rd){c, cl, 0};
    if (!rd_int(&pdu, &x) || x != (long long)rid) return 0;                         /* must answer OUR request */
    long long est, eidx; if (!rd_int(&pdu, &est) || !rd_int(&pdu, &eidx)) return 0;
    if (!rd_tlv(&pdu, &t, &c, &cl) || t != 0x30) return 0;
    if (est != 0) return 1;                                                         /* an answer, but an error (e.g. noSuchName) */
    vbl = (Rd){c, cl, 0};
    if (!rd_tlv(&vbl, &t, &c, &cl) || t != 0x30) return 0;
    vb = (Rd){c, cl, 0};
    if (!rd_tlv(&vb, &t, &c, &cl) || t != 0x06) return 0;                           /* OID (not compared: one request per id) */
    if (!rd_tlv(&vb, &t, &c, &cl)) return 0;
    if (t == 0x04) { size_t k = cl > SNMP_MAX_STR ? SNMP_MAX_STR : cl; memcpy(v->str, c, k); v->str[k] = 0; v->is_str = 1; v->ok = 1; }
    else if (t == 0x02) v->ok = dec_num(c, cl, 0, &v->num);
    else if (t == 0x41 || t == 0x42 || t == 0x43 || t == 0x46) v->ok = dec_num(c, cl, 1, &v->num);   /* Counter32, Gauge32, TimeTicks, Counter64 */
    return 1;                                                                       /* NULL / noSuchObject / noSuchInstance / endOfMibView: ok stays 0 */
}
