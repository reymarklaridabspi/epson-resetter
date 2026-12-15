/* Unit tests for native/snmp.c. Golden packets were worked out by hand from the BER rules (X.690), not produced by the code under test. */
#include "../native/snmp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int runs, fails;
#define CHECK(name, cond) do { runs++; if (!(cond)) { fails++; printf("FAIL: %s\n", name); } } while (0)

static size_t long_tlv(unsigned char *d, unsigned tag, const unsigned char *c, size_t n) {   /* always a 2-byte length */
    d[0] = (unsigned char)tag; d[1] = 0x82; d[2] = (unsigned char)(n >> 8); d[3] = (unsigned char)n; memcpy(d + 4, c, n); return n + 4;
}
int main(void) {
    unsigned char b[SNMP_MAX_PKT]; SnmpVal v;
    /* GET sysDescr.0, v1, community "public", request-id 1 */
    static const unsigned char gold[] = {0x30,0x26,0x02,0x01,0x00,0x04,0x06,'p','u','b','l','i','c',0xa0,0x19,0x02,0x01,0x01,0x02,0x01,0x00,0x02,0x01,0x00,
                                         0x30,0x0e,0x30,0x0c,0x06,0x08,0x2b,0x06,0x01,0x02,0x01,0x01,0x01,0x00,0x05,0x00};
    size_t n = snmp_build_get(b, sizeof b, "public", 0, 1, "1.3.6.1.2.1.1.1.0");
    CHECK("golden v1 GET sysDescr.0", n == sizeof gold && !memcmp(b, gold, n));
    n = snmp_build_get(b, sizeof b, "public", 1, 1, "1.3.6.1.2.1.1.1.0");
    CHECK("v2c differs only in version byte", n == sizeof gold && b[4] == 0x01 && !memcmp(b + 5, gold + 5, n - 5));
    /* request-id integer encodings: 127 -> 1 byte, 128 -> needs a leading 00, 65536, INT32_MAX */
    n = snmp_build_get(b, sizeof b, "public", 0, 127, "1.3.6.1.2.1.1.1.0"); CHECK("rid 127 = 02 01 7f", n && b[15] == 0x02 && b[16] == 0x01 && b[17] == 0x7f);
    n = snmp_build_get(b, sizeof b, "public", 0, 128, "1.3.6.1.2.1.1.1.0"); CHECK("rid 128 = 02 02 00 80", n && b[16] == 0x02 && b[17] == 0x00 && b[18] == 0x80);
    n = snmp_build_get(b, sizeof b, "public", 0, 0x7fffffff, "1.3.6.1.2.1.1.1.0"); CHECK("rid INT32_MAX = 02 04 7f ff ff ff", n && b[16] == 0x04 && b[17] == 0x7f && b[20] == 0xff);
    /* long arcs are base-128 encoded: 1.3.6.1.2.1.43.10.2.1.4.1.1 and 1.3.6.1.4.1.1248 (1248 = 0x09 0x60 -> 89 60) */
    n = snmp_build_get(b, sizeof b, "public", 0, 1, "1.3.6.1.4.1.1248.1.2.2.44.1.1.2.1");
    CHECK("large arc 1248 encodes as 89 60", n && memmem(b, n, "\x2b\x06\x01\x04\x01\x89\x60\x01", 8) != NULL);
    /* rejects */
    CHECK("bad community (quote)", snmp_build_get(b, sizeof b, "pu\"blic", 0, 1, "1.3.6.1.2.1.1.1.0") == 0);
    CHECK("bad community (empty)", snmp_build_get(b, sizeof b, "", 0, 1, "1.3.6.1.2.1.1.1.0") == 0);
    CHECK("bad community (33 chars)", snmp_build_get(b, sizeof b, "abcdefghijklmnopqrstuvwxyz0123456", 0, 1, "1.3.6.1.2.1.1.1.0") == 0);
    CHECK("bad community (space)", !snmp_community_ok("my comm") && snmp_community_ok("Pr1nt-ers_2026"));
    CHECK("bad oid text", snmp_build_get(b, sizeof b, "public", 0, 1, "1.3.6..1") == 0 && snmp_build_get(b, sizeof b, "public", 0, 1, "1") == 0 && snmp_build_get(b, sizeof b, "public", 0, 1, "1.3.6.x") == 0);
    CHECK("bad version", snmp_build_get(b, sizeof b, "public", 2, 1, "1.3.6.1.2.1.1.1.0") == 0);
    CHECK("tiny output buffer", snmp_build_get(b, 10, "public", 0, 1, "1.3.6.1.2.1.1.1.0") == 0);

    /* GetResponse, sysDescr.0 = "EPSON", request-id 1 */
    static const unsigned char resp[] = {0x30,0x2b,0x02,0x01,0x00,0x04,0x06,'p','u','b','l','i','c',0xa2,0x1e,0x02,0x01,0x01,0x02,0x01,0x00,0x02,0x01,0x00,
                                         0x30,0x13,0x30,0x11,0x06,0x08,0x2b,0x06,0x01,0x02,0x01,0x01,0x01,0x00,0x04,0x05,'E','P','S','O','N'};
    CHECK("parse string answer", snmp_parse_response(resp, sizeof resp, 1, &v) == 1 && v.ok && v.is_str && !strcmp(v.str, "EPSON"));
    CHECK("wrong request-id refused", snmp_parse_response(resp, sizeof resp, 2, &v) == 0);
    /* every truncation of a valid packet must be refused without reading out of bounds (run under ASan) */
    { int all = 1; for (size_t k = 0; k < sizeof resp; k++) { unsigned char *c = malloc(k ? k : 1); memcpy(c, resp, k); if (snmp_parse_response(c, k, 1, &v)) all = 0; free(c); } CHECK("all truncations refused", all); }
    /* error-status 2 (noSuchName): an answer, not a value */
    { unsigned char e[sizeof resp]; memcpy(e, resp, sizeof resp); e[20] = 2; CHECK("noSuchName is an answer with no value", snmp_parse_response(e, sizeof e, 1, &v) == 1 && !v.ok); }
    /* v2c exceptions (noSuchInstance 0x81) and NULL */
    { unsigned char e[] = {0x30,0x26,0x02,0x01,0x01,0x04,0x06,'p','u','b','l','i','c',0xa2,0x19,0x02,0x01,0x01,0x02,0x01,0x00,0x02,0x01,0x00,
                           0x30,0x0e,0x30,0x0c,0x06,0x08,0x2b,0x06,0x01,0x02,0x01,0x01,0x01,0x00,0x81,0x00};
      CHECK("noSuchInstance has no value", snmp_parse_response(e, sizeof e, 1, &v) == 1 && !v.ok); }
    /* Counter32 = 4294967295 (needs the 00 pad byte) */
    { unsigned char e[] = {0x30,0x2b,0x02,0x01,0x00,0x04,0x06,'p','u','b','l','i','c',0xa2,0x1e,0x02,0x01,0x07,0x02,0x01,0x00,0x02,0x01,0x00,
                           0x30,0x13,0x30,0x11,0x06,0x08,0x2b,0x06,0x01,0x02,0x01,0x01,0x01,0x00,0x41,0x05,0x00,0xff,0xff,0xff,0xff};
      CHECK("Counter32 max", snmp_parse_response(e, sizeof e, 7, &v) == 1 && v.ok && !v.is_str && v.num == 4294967295LL); }
    /* hostile input: random bytes and length bombs must never crash or hang */
    { srand(12345); int bad = 0; for (int i = 0; i < 20000; i++) { unsigned char r[80]; size_t k = (size_t)(rand() % 80); for (size_t j = 0; j < k; j++) r[j] = (unsigned char)rand();
        if (k > 2 && (i & 1)) { r[0] = 0x30; r[2] = 0x02; } snmp_parse_response(r, k, 1, &v); (void)bad; } CHECK("20000 random packets survived", 1); }
    { unsigned char e[] = {0x30,0x84,0xff,0xff,0xff,0xff,0x02,0x01,0x00}; CHECK("length bomb refused", snmp_parse_response(e, sizeof e, 1, &v) == 0); }
    { unsigned char e[] = {0x30,0x80,0x02,0x01,0x00,0x00,0x00}; CHECK("indefinite length refused", snmp_parse_response(e, sizeof e, 1, &v) == 0); }
    /* a 250-byte string is truncated to 200, never overflowed */
    { unsigned char s[256], oid[] = {0x06,0x08,0x2b,0x06,0x01,0x02,0x01,0x01,0x01,0x00}, a[300], b[320], c[340], d[360], e[380], f[400]; size_t la, lb, lc, ld;
      memset(s, 'A', sizeof s);
      memcpy(a, oid, 10); la = 10; la += long_tlv(a + la, 0x04, s, 250);               /* OID + OCTET STRING */
      lb = long_tlv(b, 0x30, a, la);                                                   /* VarBind */
      lc = long_tlv(c, 0x30, b, lb);                                                   /* VarBindList */
      static const unsigned char ids[] = {0x02,0x01,0x01,0x02,0x01,0x00,0x02,0x01,0x00}; memcpy(d, ids, 9); memcpy(d + 9, c, lc); ld = 9 + lc;
      lc = long_tlv(e, 0xa2, d, ld);                                                   /* GetResponse-PDU */
      static const unsigned char hd[] = {0x02,0x01,0x00,0x04,0x01,'x'}; memcpy(f, hd, 6); memcpy(f + 6, e, lc); ld = 6 + lc;
      unsigned char out[420]; size_t L = long_tlv(out, 0x30, f, ld);
      CHECK("oversize string truncated to 200", snmp_parse_response(out, L, 1, &v) == 1 && v.ok && strlen(v.str) == SNMP_MAX_STR); }
    printf("%d snmp checks, %d failed\n", runs, fails); return fails ? 1 : 0;
}
