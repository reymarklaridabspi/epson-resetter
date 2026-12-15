#ifndef ERP_SNMP_H
#define ERP_SNMP_H
#include <stddef.h>
#include <stdint.h>
/* Minimal SNMP v1/v2c GET. Pure encode/decode (no sockets), so it is unit-tested on any machine. */
#define SNMP_MAX_PKT 1400
#define SNMP_MAX_STR 200
typedef struct { int ok; int is_str; long long num; char str[SNMP_MAX_STR + 1]; } SnmpVal;

/* Valid community: 1..32 printable ASCII, no quotes/backslash/space-control. */
int    snmp_community_ok(const char *c);
/* Builds a GET for one OID given as dotted text ("1.3.6.1.2.1.1.1.0"). Returns packet length, 0 on error. */
size_t snmp_build_get(unsigned char *out, size_t cap, const char *community, int version /* 0=v1, 1=v2c */,
                      int32_t request_id, const char *oid);
/* Parses a GET response. Returns 1 if it is a well-formed answer to request_id carrying a value
   (noSuchObject/noSuchInstance/endOfMibView and error-status != 0 give ok=0 but still return 1). */
int    snmp_parse_response(const unsigned char *p, size_t n, int32_t request_id, SnmpVal *v);
#endif
