/* Epson Resetter Pro - native host.
 *
 * A small, dependency-free local web server. It serves the interface to an
 * app-style Edge/Chrome window on 127.0.0.1, runs the official EWR engine on
 * request (only with a strict argument whitelist), and keeps the activity log
 * and service history on disk. The backend owns the complete reset transaction
 * and durable attempt records. The interface handles presentation and discovery.
 */
#include "plat.h"
#include "snmp.h"
#include "collect.h"
#include "util.h"
#ifdef APP_WINDOWS
#define EWR_NAME "ewr.exe"
#else
#define EWR_NAME "ewr"
#endif

extern const unsigned char UI_HTML[];
extern const unsigned UI_HTML_LEN;

#define VERSION "1.7.0"
#define MAX_HDR 16384
#define MAX_BODY (2u * 1024u * 1024u)
#define IDLE_MS 150000LL
#define RUN_TIMEOUT_MS 150000

static char g_dir[1024], g_data[1100], g_logfile[1200], g_histfile[1200], g_mapfile[1200], g_portfile[1200], g_profile[1200];
static char g_engdir[1100], g_eng[1200], g_db[1200], g_trace[1200], g_setfile[1200];
static char g_token[44], g_ownhost[2][40];
static int g_port;
static volatile long long g_last;
static volatile int g_busy, g_conns;
static volatile int g_shutdown;
static long long g_logbytes, g_idle = IDLE_MS;
static int g_runto = RUN_TIMEOUT_MS;

static int cteq(const char *a, const char *b) {            /* constant-time string compare */
    size_t x = strlen(a), y = strlen(b); unsigned char d = (unsigned char)(x != y);
    for (size_t i = 0; i < x && i < y; i++) d |= (unsigned char)(a[i] ^ b[i]);
    return d == 0;
}

/* ------------------------------------------------------------ logging */
static void log_raw(const char *kind, const char *text, size_t n) {
    char ts[24]; plat_now(ts, sizeof ts);
    Buf b = {0};
    char head[64]; fmt(head, sizeof head, "[%s] %-5s ", ts, kind);
    b_str(&b, head); b_add(&b, text, n);
    if (!b.n || b.p[b.n - 1] != '\n') b_str(&b, "\r\n");
    plat_lock(0);
    if (g_logbytes > 2000000) {
        char old[1210]; fmt(old, sizeof old, "%s.old", g_logfile);
        plat_rename_over(g_logfile, old); g_logbytes = 0;
    }
    if (plat_append(g_logfile, b.p, b.n)) g_logbytes += (long long)b.n;
    plat_unlock(0);
    free(b.p);
}
static void logf_(const char *kind, const char *f, ...) {
    char m[2048]; va_list ap; va_start(ap, f); VSN(m, sizeof m, f, ap); va_end(ap); m[sizeof m - 1] = 0;
    log_raw(kind, m, strlen(m));
}

/* ------------------------------------------------------------ engine argument whitelist */
static int model_ok(const char *s) {
    size_t n = strlen(s);
    if (n < 1 || n > 63) return 0;
    if (!((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z') || (s[0] >= '0' && s[0] <= '9'))) return 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == ' ' || c == '.' || c == '_' || c == '+' || c == '(' || c == ')' || c == '/' || c == '-')) return 0;
    }
    return 1;
}
static int iface_ok(const char *s) {
    size_t n = strlen(s);
    if (n < 1 || n > 3) return 0;
    for (size_t i = 0; i < n; i++) if (s[i] < '0' || s[i] > '9') return 0;
    return 1;
}
/* Returns 1 and sets *write if the argument list is an allowed EWR invocation. */
static int args_ok(char **a, int n, int *write) {
    int verbs = 0, model = 0, ip = 0, ifc = 0, json = 0, noup = 0, yes = 0, force_yes = 0;
    if (n < 1 || n > 12) return 0;
    for (int i = 0; i < n; i++) {
        const char *s = a[i];
        if (!strcmp(s, "--list") || !strcmp(s, "--status") || !strcmp(s, "--dry-run") || !strcmp(s, "--info")) verbs++;
        else if (!strcmp(s, "--yes")) { verbs++; yes = 1; }
        else if (!strcmp(s, "--force-yes")) { verbs++; force_yes = 1; }   /* a separate, mutually exclusive write verb: see below */
        else if (!strcmp(s, "--json")) { if (json++) return 0; }
        else if (!strcmp(s, "--no-update")) { if (noup++) return 0; }
        else if (!strcmp(s, "--model")) { if (model++ || i + 1 >= n || !model_ok(a[i + 1])) return 0; i++; }
        else if (!strcmp(s, "--ip")) { if (ip++ || i + 1 >= n || !ip_ok(a[i + 1])) return 0; i++; }
        else if (!strcmp(s, "--interface")) { if (ifc++ || i + 1 >= n || !iface_ok(a[i + 1])) return 0; i++; }
        else return 0;
    }
    if (verbs != 1) return 0;   /* --yes and --force-yes together would be two verbs at once: rejected, same as any other combination */
    if ((yes || force_yes) && !(model && (ip + ifc) <= 1 && json && noup)) return 0;
    /* a write always names --model; it may also pin a network address or a USB interface, but need not pin both at once,
       and a single-interface USB printer must be allowed to omit --interface entirely (that flag disables the engine's
       own protocol fallback -- see --help -- which some models require even just to answer). The engine's own --model
       mismatch check is the real safety net for an unpinned USB write, not this whitelist.
       --force-yes overrides two further checks inside the engine itself (a model mismatch, and an active printer
       error or database conflict) -- its own help text calls it "a last resort, not an automation default", so the
       interface only ever sends it as a distinct, separately confirmed follow-up after a plain --yes was refused. */
    *write = yes || force_yes; return 1;
}


/* ------------------------------------------------------------ settings (data\settings.json) */
static char g_comm[40] = "public", g_ranges[420], g_tracked[2400], g_share[250];     /* tracked = comma separated printer addresses for the daily page counter */

static int ranges_text_ok(const char *s) {        /* what the interface stores for "last used ranges": digits . / - , ; and spaces */
    size_t n = strlen(s); if (n > 400) return 0;
    for (size_t i = 0; i < n; i++) { char c = s[i]; if (!((c >= '0' && c <= '9') || c == '.' || c == '/' || c == '-' || c == ',' || c == ';' || c == ' ')) return 0; }
    return 1;
}
static int json_key(const char *doc, const char *key, char *out, size_t cap) {      /* "key":"value", with \\ and \" unescaped */
    char pat[48]; fmt(pat, sizeof pat, "\"%s\":\"", key);
    const char *p = find(doc, strlen(doc), pat); if (!p) return 0;
    size_t k = 0;
    for (p += strlen(pat); *p && *p != '"'; p++) {
        if (*p == '\\' && p[1]) p++;
        if (k + 1 >= cap) return 0;
        out[k++] = *p;
    }
    out[k] = 0; return *p == '"';
}
static int tracked_ok(const char *s) {            /* printer addresses separated by commas/spaces: stored normalised as a,b,c */
    char t[2400]; if (strlen(s) >= sizeof t) return 0;
    cpy(t, sizeof t, s); int n = 0;
    for (char *q = t; *q;) {
        while (*q == ',' || *q == ' ' || *q == ';' || *q == '\n' || *q == '\r') q++;
        if (!*q) break;
        char *e = q; while (*e && *e != ',' && *e != ' ' && *e != ';' && *e != '\n' && *e != '\r') e++;
        char c = *e; *e = 0; uint32_t a;
        if (!parse_ip32(q, &a) || !addr_usable(a, col_allow_loop) || ++n > COL_MAX_PRINTERS) return 0;
        *e = c; q = e;
    }
    return 1;
}
static void tracked_norm(const char *in, char *out, size_t cap) {
    size_t k = 0; out[0] = 0;
    for (const char *q = in; *q;) {
        while (*q == ',' || *q == ' ' || *q == ';' || *q == '\n' || *q == '\r') q++;
        if (!*q) break;
        const char *e = q; while (*e && *e != ',' && *e != ' ' && *e != ';' && *e != '\n' && *e != '\r') e++;
        size_t L = (size_t)(e - q); int dup = 0; char tok[20]; if (L >= sizeof tok) { q = e; continue; } memcpy(tok, q, L); tok[L] = 0;
        for (const char *c = out; *c;) { const char *d = strchr(c, ','); size_t dl = d ? (size_t)(d - c) : strlen(c); if (dl == L && !memcmp(c, tok, L)) dup = 1; c += dl + (d ? 1 : 0); if (!d) break; }
        if (!dup && k + L + 2 < cap) { if (k) out[k++] = ','; memcpy(out + k, tok, L); k += L; out[k] = 0; }
        q = e;
    }
}
static void settings_json(Buf *b) {
    char comm[40], rng[420], trk[2400], sh[250]; plat_lock(0); cpy(comm, sizeof comm, g_comm); cpy(rng, sizeof rng, g_ranges); cpy(trk, sizeof trk, g_tracked); cpy(sh, sizeof sh, g_share); plat_unlock(0);
    b_str(b, "{\"snmpCommunity\":\""); b_json(b, comm, strlen(comm)); b_str(b, "\",\"scanRanges\":\""); b_json(b, rng, strlen(rng));
    b_str(b, "\",\"trackedPrinters\":\""); b_json(b, trk, strlen(trk)); b_str(b, "\",\"sharedFolder\":\""); b_json(b, sh, strlen(sh)); b_str(b, "\"}");
}
static void settings_save(void) {
    Buf b = {0}; settings_json(&b); b_str(&b, "\n");
    if (!b.p || !plat_write(g_setfile, b.p, b.n)) logf_("ERR", "could not save settings");
    free(b.p);
}
static void settings_load(void) {
    size_t n = 0; char *d = plat_read_tail(g_setfile, 8192, &n); char v[2400]; if (!d) return;
    if (json_key(d, "snmpCommunity", v, sizeof v) && snmp_community_ok(v) && strlen(v) < sizeof g_comm) cpy(g_comm, sizeof g_comm, v);
    if (json_key(d, "scanRanges", v, sizeof v) && ranges_text_ok(v)) cpy(g_ranges, sizeof g_ranges, v);
    if (json_key(d, "trackedPrinters", v, sizeof v) && tracked_ok(v)) cpy(g_tracked, sizeof g_tracked, v);
    if (json_key(d, "sharedFolder", v, sizeof v) && (!v[0] || (path_ok(v) && strlen(v) < sizeof g_share))) cpy(g_share, sizeof g_share, v);
    free(d);
}

/* ------------------------------------------------------------ SNMP range scan */
#define SCAN_MAX 1000
typedef struct { uint32_t ip; char descr[SNMP_MAX_STR + 1], name[SNMP_MAX_STR + 1]; } Hit;
enum { SC_IDLE, SC_RUN, SC_DONE, SC_CANCEL, SC_ERR };
static struct {
    int state, total, pct, nhit; const char *phase; uint32_t *addr; int *hitof; Hit *hit;
    volatile int cancel; char err[200], comm[40];
} g_sc;


/* Ranges: CIDR (10.10.1.0/24), a single address, or first-last (10.10.1.10-10.10.1.50); separated by spaces, commas, semicolons or new lines. */
static int parse_ranges(const char *text, uint32_t *list, int *count, char *err, size_t ecap) {
    char t[2100]; size_t tl = strlen(text); int n = 0, any = 0;
    if (tl >= sizeof t) { fmt(err, ecap, "That is too much text. Enter fewer ranges."); return 0; }
    memcpy(t, text, tl + 1);
    for (size_t i = 0; i < tl;) {
        while (i < tl && (t[i] == ' ' || t[i] == ',' || t[i] == ';' || t[i] == '\n' || t[i] == '\r' || t[i] == '\t')) i++;
        if (i >= tl) break;
        size_t st = i; while (i < tl && !(t[i] == ' ' || t[i] == ',' || t[i] == ';' || t[i] == '\n' || t[i] == '\r' || t[i] == '\t')) i++;
        char tok[80]; size_t L = i - st; if (L >= sizeof tok) { fmt(err, ecap, "\"%.20s...\" is not a valid range.", t + st); return 0; }
        memcpy(tok, t + st, L); tok[L] = 0; any = 1;
        uint32_t first, last; char *slash = strchr(tok, '/'), *dash = strchr(tok, '-');
        if (slash) {
            *slash = 0; uint32_t ip; int pfx = 0, dg = 0;
            for (const char *q = slash + 1; *q; q++) { if (*q < '0' || *q > '9' || ++dg > 2) { pfx = -1; break; } pfx = pfx * 10 + (*q - '0'); }
            if (!parse_ip32(tok, &ip) || pfx < 0 || pfx > 32 || !dg) { *slash = '/'; fmt(err, ecap, "\"%s\" is not a valid range. Example: 10.10.1.0/24", tok); return 0; }
            uint32_t mask = pfx == 0 ? 0 : 0xffffffffu << (32 - pfx);
            first = ip & mask; last = first | ~mask;
            if (pfx <= 30) { first++; last--; }                                        /* skip network and broadcast address */
            if ((uint64_t)last - first + 1 > SCAN_MAX) { fmt(err, ecap, "/%d is %lu addresses. The limit is %d per scan: use /23 or smaller, or scan in parts.", pfx, (unsigned long)((uint64_t)last - first + 1), SCAN_MAX); return 0; }
        } else if (dash) {
            *dash = 0;
            if (!parse_ip32(tok, &first) || !parse_ip32(dash + 1, &last) || last < first) { *dash = '-'; fmt(err, ecap, "\"%s\" is not a valid range. Example: 10.10.1.10-10.10.1.50", tok); return 0; }
            if ((uint64_t)last - first + 1 > SCAN_MAX) { fmt(err, ecap, "That range is %lu addresses. The limit is %d per scan.", (unsigned long)((uint64_t)last - first + 1), SCAN_MAX); return 0; }
        } else {
            if (!parse_ip32(tok, &first)) { fmt(err, ecap, "\"%s\" is not a valid address or range.", tok); return 0; }
            last = first;
        }
        for (uint64_t a = first; a <= last; a++) {
            if (!addr_usable((uint32_t)a, col_allow_loop)) { fmt(err, ecap, "%s: loopback, 0.x.x.x and multicast addresses cannot be scanned.", tok); return 0; }
            int dup = 0; for (int k = 0; k < n; k++) if (list[k] == (uint32_t)a) { dup = 1; break; }
            if (dup) continue;
            if (n >= SCAN_MAX) { fmt(err, ecap, "That is more than %d addresses in total. Scan fewer ranges at a time.", SCAN_MAX); return 0; }
            list[n++] = (uint32_t)a;
        }
    }
    if (!any || !n) { fmt(err, ecap, "Enter at least one range, for example 10.10.1.0/24."); return 0; }
    *count = n; return 1;
}

static const char *const OID_SYSDESCR = "1.3.6.1.2.1.1.1.0", *const OID_DEVDESCR = "1.3.6.1.2.1.25.3.2.1.3.1";   /* sysDescr.0, hrDeviceDescr.1 */

static void sc_send(sock_t s, int round, int idx) {
    unsigned char pkt[SNMP_MAX_PKT];
    size_t n = snmp_build_get(pkt, sizeof pkt, g_sc.comm, 0, (int32_t)(((unsigned)round << 16) | (unsigned)idx), round == 1 ? OID_SYSDESCR : OID_DEVDESCR);
    if (n) plat_udp_send(s, g_sc.addr[idx], col_snmp_port, pkt, (int)n);
}
static void sc_handle(const unsigned char *p, int n, uint32_t from, int round) {
    int idx = -1; SnmpVal v;
    for (int i = 0; i < g_sc.total; i++) if (g_sc.addr[i] == from) { idx = i; break; }       /* only addresses we asked, from the address we asked */
    if (idx < 0 || !snmp_parse_response(p, (size_t)n, (int32_t)(((unsigned)round << 16) | (unsigned)idx), &v)) return;
    plat_lock(0);
    if (round == 1 && g_sc.hitof[idx] < 0 && g_sc.nhit < g_sc.total) {
        Hit *h = &g_sc.hit[g_sc.nhit]; h->ip = from; if (v.ok && v.is_str) cpy(h->descr, sizeof h->descr, v.str);
        g_sc.hitof[idx] = g_sc.nhit++;
    } else if (round == 2 && g_sc.hitof[idx] >= 0 && v.ok && v.is_str) cpy(g_sc.hit[g_sc.hitof[idx]].name, sizeof g_sc.hit[0].name, v.str);
    plat_unlock(0);
}
static void sc_listen(sock_t s, int round, int total_ms) {        /* collect replies until the time is up (or the scan is cancelled) */
    long long end = plat_ms() + total_ms; unsigned char buf[2048];
    while (!g_sc.cancel) {
        long long left = end - plat_ms(); if (left <= 0) break;
        uint32_t from = 0; int k = plat_udp_recv(s, buf, sizeof buf, &from, left > 100 ? 100 : (int)left);
        if (k > 0) sc_handle(buf, k, from, round); else if (k < 0) plat_sleep(5);
    }
}
static void sc_set(const char *phase, int pct) { plat_lock(0); g_sc.phase = phase; g_sc.pct = pct; plat_unlock(0); }
static int hit_cmp_swap(const Hit *a, const Hit *b) { return a->ip > b->ip; }

static void scan_thread(void *arg) {
    (void)arg; int total = g_sc.total; sock_t s = plat_udp_open();
    if (s == SOCK_BAD) {
        plat_lock(0); cpy(g_sc.err, sizeof g_sc.err, "Windows could not open a network socket for the scan."); g_sc.state = SC_ERR; plat_unlock(0);
        logf_("ERR", "range scan: could not open UDP socket"); return;
    }
    for (int pass = 1; pass <= 2 && !g_sc.cancel; pass++) {          /* pass 2 re-asks silent addresses: the first packet to a host is often lost while its MAC address is looked up */
        int chunk = 0;
        for (int i = 0; i < total && !g_sc.cancel; i++) {
            if (g_sc.hitof[i] >= 0) continue;
            sc_send(s, 1, i);
            if (++chunk == 32) { chunk = 0; sc_listen(s, 1, 30); }   /* pace the burst and pick up early answers */
            if ((i & 15) == 0) sc_set(pass == 1 ? "probing" : "retrying", (pass - 1) * 45 + (int)(45LL * i / total));
        }
        sc_set(pass == 1 ? "probing" : "retrying", pass * 45); sc_listen(s, 1, 1200);
    }
    for (int attempt = 0; attempt < 2 && !g_sc.cancel; attempt++) {  /* ask each answering device for its model name */
        int asked = 0; sc_set("identifying", 90 + attempt * 4);
        for (int i = 0; i < total; i++) { int h = g_sc.hitof[i]; if (h >= 0 && !g_sc.hit[h].name[0]) { sc_send(s, 2, i); asked++; } }
        if (!asked) break;
        sc_listen(s, 2, 900);
    }
    plat_close(s);
    plat_lock(0);
    for (int i = 1; i < g_sc.nhit; i++) { Hit t = g_sc.hit[i]; int j = i - 1; while (j >= 0 && hit_cmp_swap(&g_sc.hit[j], &t)) { g_sc.hit[j + 1] = g_sc.hit[j]; j--; } g_sc.hit[j + 1] = t; }
    int hits = g_sc.nhit, cancelled = g_sc.cancel; g_sc.state = cancelled ? SC_CANCEL : SC_DONE; g_sc.pct = 100; g_sc.phase = "done";
    plat_unlock(0);
    logf_("SCAN", "range scan %s: %d of %d address(es) answered SNMP", cancelled ? "cancelled" : "finished", hits, total);
}

/* ------------------------------------------------------------ HTTP */
typedef struct { char method[8], path[200], host[80], token[64], origin[100]; size_t clen, blen; char *body; } Req;

static const char *status_text(int c) {
    return c == 200 ? "OK" : c == 400 ? "Bad Request" : c == 403 ? "Forbidden" : c == 404 ? "Not Found" :
           c == 405 ? "Method Not Allowed" : c == 413 ? "Payload Too Large" : c == 431 ? "Request Header Fields Too Large" : "Internal Server Error";
}
static void send_all(sock_t s, const char *d, size_t n) {
    while (n) { int k = plat_send(s, d, n > 65536 ? 65536 : (int)n); if (k <= 0) return; d += k; n -= (size_t)k; }
}
static void respond(sock_t s, int code, const char *ctype, const char *body, size_t n, int html) {
    char h[640];
    fmt(h, sizeof h, "HTTP/1.1 %d %s\r\nContent-Type: %s; charset=utf-8\r\nContent-Length: %lu\r\nCache-Control: no-store\r\n"
        "X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n%sConnection: close\r\n\r\n",
        code, status_text(code), ctype, (unsigned long)n,
        html ? "Content-Security-Policy: default-src 'self'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src 'self' data:; connect-src 'self'; base-uri 'none'; form-action 'none'\r\n" : "");
    send_all(s, h, strlen(h)); send_all(s, body, n);
}
static void fail(sock_t s, int code, const char *msg) { respond(s, code, "text/plain", msg, strlen(msg), 0); }
static void json_err(sock_t s, const char *msg) {
    Buf b = {0}; b_str(&b, "{\"ok\":false,\"error\":\""); b_json(&b, msg, strlen(msg)); b_str(&b, "\"}");
    respond(s, 200, "application/json", b.p, b.n, 0); free(b.p);
}

static int read_req(sock_t s, Req *r) {
    char *h = malloc(MAX_HDR + 1); size_t have = 0; const char *end = NULL; int code = 400;
    memset(r, 0, sizeof *r);
    if (!h) return 0;
    while (!end) {
        if (have >= MAX_HDR) { code = 431; goto bad; }
        int k = plat_recv(s, h + have, (int)(MAX_HDR - have));
        if (k <= 0) { free(h); return 0; }                 /* idle or closed connection: just drop it */
        have += (size_t)k; h[have] = 0; end = find(h, have, "\r\n\r\n");
    }
    size_t hl = (size_t)(end - h) + 4;
    const char *sp1 = memchr(h, ' ', hl), *sp2 = sp1 ? memchr(sp1 + 1, ' ', (size_t)(h + hl - sp1 - 1)) : NULL;
    if (!sp1 || !sp2 || sp1 - h > 7 || sp2 - sp1 - 1 > 199 || sp2 == sp1 + 1) goto bad;
    memcpy(r->method, h, (size_t)(sp1 - h)); memcpy(r->path, sp1 + 1, (size_t)(sp2 - sp1 - 1));
    for (char *q = r->path; *q; q++) if (*q == '?' || *q == '#') { *q = 0; break; }
    for (const char *ln = memchr(h, '\n', hl); ln && ln + 1 < h + hl; ) {
        ln++; const char *e = memchr(ln, '\r', (size_t)(h + hl - ln)); if (!e || e == ln) break;
        size_t L = (size_t)(e - ln); const char *c = memchr(ln, ':', L); if (!c) { ln = e + 1; continue; }
        size_t nl = (size_t)(c - ln); const char *v = c + 1; while (v < e && *v == ' ') v++; size_t vl = (size_t)(e - v);
        if (nl == 4 && ieq(ln, "host", 4) && vl < sizeof r->host) { memcpy(r->host, v, vl); r->host[vl] = 0; }
        else if (nl == 7 && ieq(ln, "x-token", 7) && vl < sizeof r->token) { memcpy(r->token, v, vl); r->token[vl] = 0; }
        else if (nl == 6 && ieq(ln, "origin", 6) && vl < sizeof r->origin) { memcpy(r->origin, v, vl); r->origin[vl] = 0; }
        else if (nl == 14 && ieq(ln, "content-length", 14)) {
            size_t x = 0; for (const char *d = v; d < e && *d >= '0' && *d <= '9'; d++) { x = x * 10 + (size_t)(*d - '0'); if (x > MAX_BODY) { code = 413; goto bad; } }
            r->clen = x;
        }
        ln = e + 1;
    }
    r->body = malloc(r->clen + 1); if (!r->body) goto bad;
    size_t got = have - hl; if (got > r->clen) got = r->clen;
    memcpy(r->body, h + hl, got);
    while (got < r->clen) { int k = plat_recv(s, r->body + got, (int)(r->clen - got)); if (k <= 0) { free(r->body); r->body = NULL; free(h); return 0; } got += (size_t)k; }
    r->body[got] = 0; r->blen = got; free(h); return 1;
bad:
    free(h); fail(s, code, status_text(code)); return 0;
}

static int host_ok(const Req *r) { return !strcmp(r->host, g_ownhost[0]) || !strcmp(r->host, g_ownhost[1]); }

/* ---- /api/run ---- */
static void api_run(sock_t s, Req *r) {
    if(g_shutdown){json_err(s,"The app is restarting to finish an update.");return;}
    char *lines[13]; int n = 0, write = 0; char *p = r->body;
    while (*p && n < 13) {
        lines[n++] = p; char *e = strchr(p, '\n'); if (e) { *e = 0; p = e + 1; } else p += strlen(p);
        size_t L = strlen(lines[n - 1]); if (L && lines[n - 1][L - 1] == '\r') lines[n - 1][L - 1] = 0;
    }
    if (*p || !args_ok(lines, n, &write)) { logf_("WARN", "rejected engine request"); json_err(s, "That engine command is not allowed."); return; }
    if (write) { json_err(s, "Direct engine writes are disabled. Use the verified reset workflow."); return; }
    if (!plat_exists(g_eng)) { json_err(s, "The EWR engine was not found. Keep the 'engine' folder (ewr.exe and database.json) next to this program."); return; }
    char cmd[400]; cmd[0] = 0; for (int i = 0; i < n; i++) { size_t u = strlen(cmd); fmt(cmd + u, sizeof cmd - u, "%s%s", u ? " " : "", lines[i]); }
    plat_lock(1); g_busy++;
    if(g_shutdown){g_busy--;plat_unlock(1);json_err(s,"The app is restarting to finish an update.");return;}
    logf_("RUN", "%s%s", write ? "[WRITE] " : "", cmd);
    char *out = NULL; size_t on = 0; int code = -1;
    int ok = plat_run(g_eng, (const char *const *)lines, n, g_engdir, &out, &on, &code, g_runto);
    g_busy--; g_last = plat_ms(); plat_unlock(1);
    if (!ok) { logf_("ERR", "engine could not be started"); json_err(s, "Windows could not start the engine (ewr.exe). Check that it is not blocked by antivirus."); return; }
    char head[48]; fmt(head, sizeof head, "exit=%d\r\n", code);
    Buf lg = {0}; b_str(&lg, head); b_add(&lg, out ? out : "", on > 20000 ? 20000 : on); utf8_clean(lg.p, lg.n); log_raw("OUT", lg.p, lg.n); free(lg.p);
    Buf b = {0}; char t[48]; fmt(t, sizeof t, "{\"ok\":true,\"code\":%d,\"out\":\"", code);
    b_str(&b, t); if (out) b_json(&b, out, on); b_str(&b, "\"}");
    respond(s, 200, "application/json", b.p, b.n, 0); free(b.p); free(out);
}

#include "reset.h"
#include "update.h"
#include "engine_update.h"

/* ---- /api/rangescan, /api/settings ---- */
static void api_rangescan_start(sock_t s, Req *r) {
    uint32_t *list = malloc(SCAN_MAX * sizeof *list); int n = 0; char err[240];
    if (!list) { json_err(s, "Out of memory."); return; }
    if (r->blen > 2000) { free(list); json_err(s, "That is too much text. Enter fewer ranges."); return; }
    if (!parse_ranges(r->body, list, &n, err, sizeof err)) { free(list); json_err(s, err); return; }
    plat_lock(0);
    if (g_sc.state == SC_RUN) { plat_unlock(0); free(list); json_err(s, "A range scan is already running."); return; }
    free(g_sc.addr); free(g_sc.hitof); free(g_sc.hit); g_sc.addr = list; g_sc.hitof = malloc((size_t)n * sizeof(int)); g_sc.hit = calloc((size_t)n, sizeof(Hit));
    if (!g_sc.hitof || !g_sc.hit) { free(g_sc.hitof); free(g_sc.hit); g_sc.hitof = NULL; g_sc.hit = NULL; g_sc.addr = NULL; g_sc.state = SC_IDLE; plat_unlock(0); free(list); json_err(s, "Out of memory."); return; }
    for (int i = 0; i < n; i++) g_sc.hitof[i] = -1;
    g_sc.total = n; g_sc.nhit = 0; g_sc.pct = 0; g_sc.phase = "probing"; g_sc.cancel = 0; g_sc.err[0] = 0; cpy(g_sc.comm, sizeof g_sc.comm, g_comm); g_sc.state = SC_RUN;
    char norm[420]; size_t k = 0;                                   /* remember the ranges (one line per range becomes comma separated) */
    for (size_t i = 0; i < r->blen && k + 2 < sizeof norm; i++) { char c = r->body[i]; if (c == '\n' || c == '\r') c = ','; norm[k++] = c; }
    norm[k] = 0; if (ranges_text_ok(norm)) cpy(g_ranges, sizeof g_ranges, norm);
    int custom = strcmp(g_comm, "public") != 0;
    plat_unlock(0);
    settings_save();
    logf_("SCAN", "range scan started: %d address(es), community: %s", n, custom ? "custom" : "default");   /* the community itself is never logged */
    if (!plat_thread(scan_thread, NULL)) {
        plat_lock(0); g_sc.state = SC_ERR; cpy(g_sc.err, sizeof g_sc.err, "Could not start the scan."); plat_unlock(0);
        json_err(s, "Could not start the scan."); return;
    }
    char o[48]; fmt(o, sizeof o, "{\"ok\":true,\"total\":%d}", n); respond(s, 200, "application/json", o, strlen(o), 0);
}
static void api_rangescan_status(sock_t s) {
    static const char *const names[] = {"idle", "running", "done", "cancelled", "error"};
    Buf b = {0}; char t[96]; plat_lock(0);
    fmt(t, sizeof t, "{\"state\":\"%s\",\"phase\":\"%s\",\"pct\":%d,\"total\":%d,\"found\":%d,\"error\":\"", names[g_sc.state], g_sc.phase ? g_sc.phase : "", g_sc.pct, g_sc.total, g_sc.nhit);
    b_str(&b, t); b_json(&b, g_sc.err, strlen(g_sc.err)); b_str(&b, "\",\"hits\":[");
    for (int i = 0; i < g_sc.nhit; i++) {
        char ip[20]; ip_text(g_sc.hit[i].ip, ip, sizeof ip);
        if (i) b_str(&b, ",");
        b_str(&b, "{\"ip\":\""); b_str(&b, ip); b_str(&b, "\",\"name\":\""); b_json(&b, g_sc.hit[i].name, strlen(g_sc.hit[i].name));
        b_str(&b, "\",\"descr\":\""); b_json(&b, g_sc.hit[i].descr, strlen(g_sc.hit[i].descr)); b_str(&b, "\"}");
    }
    plat_unlock(0); b_str(&b, "]}");
    respond(s, 200, "application/json", b.p, b.n, 0); free(b.p);
}
static void api_settings_get(sock_t s) { Buf b = {0}; settings_json(&b); respond(s, 200, "application/json", b.p, b.n, 0); free(b.p); }
static void api_settings_set(sock_t s, Req *r) {                    /* body: "key=value" lines; any of snmpCommunity, scanRanges, trackedPrinters, sharedFolder */
    char comm[40], rng[420], trk[2400], sh[250]; int hc = 0, hr = 0, ht = 0, hs = 0; char *p = r->body;
    if (r->blen > 4000) { json_err(s, "Settings rejected."); return; }
    while (*p) {
        char *e = strchr(p, '\n'); if (e) *e = 0;
        size_t L = strlen(p); if (L && p[L - 1] == '\r') p[L - 1] = 0;
        if (!strncmp(p, "snmpCommunity=", 14)) { if (strlen(p + 14) >= sizeof comm || !snmp_community_ok(p + 14)) { json_err(s, "The SNMP community must be 1 to 32 visible characters without spaces, quotes or backslashes."); return; } cpy(comm, sizeof comm, p + 14); hc = 1; }
        else if (!strncmp(p, "scanRanges=", 11)) { if (!ranges_text_ok(p + 11)) { json_err(s, "Those ranges contain characters that are not allowed."); return; } cpy(rng, sizeof rng, p + 11); hr = 1; }
        else if (!strncmp(p, "trackedPrinters=", 16)) { if (!tracked_ok(p + 16)) { json_err(s, "The tracked printers must be valid addresses (at most 256), separated by commas."); return; } tracked_norm(p + 16, trk, sizeof trk); ht = 1; }
        else if (!strncmp(p, "sharedFolder=", 13)) { if (p[13] && (!path_ok(p + 13) || strlen(p + 13) >= sizeof sh)) { json_err(s, "The shared folder must be a full path such as \\\\server\\prints or D:\\Prints (no wildcards or quotes)."); return; } cpy(sh, sizeof sh, p + 13); hs = 1; }
        else if (*p) { json_err(s, "Unknown setting."); return; }
        if (!e) break;
        p = e + 1;
    }
    plat_lock(0); if (hc) cpy(g_comm, sizeof g_comm, comm); if (hr) cpy(g_ranges, sizeof g_ranges, rng); if (ht) cpy(g_tracked, sizeof g_tracked, trk); if (hs) cpy(g_share, sizeof g_share, sh); plat_unlock(0);
    settings_save(); logf_("UI", "settings saved%s%s%s", hc ? " (SNMP community changed)" : "", ht ? " (tracked printers changed)" : "", hs ? " (shared folder changed)" : "");
    respond(s, 200, "application/json", "{\"ok\":true}", 11, 0);
}

/* ---- setup guide checks, collector actions, audit files ---- */
static int g_col_busy;                                              /* one elevated action at a time */
static void api_check(sock_t s, Req *r) {                           /* one printer: reachable? answers SNMP? has a page counter? */
    uint32_t ip; char ips[20];
    if (r->blen > 40 || !ip_ok(r->body) || !parse_ip32(r->body, &ip) || !addr_usable(ip, col_allow_loop)) { json_err(s, "Enter a valid printer address."); return; }
    ip_text(ip, ips, sizeof ips);
    int ports[8], np = 0, any = 0; char env[80];
    if (plat_getenv("ERP_TCP_PORTS", env, sizeof env)) { for (char *q = env; *q && np < 8;) { ports[np++] = atoi(q); while (*q && *q != ',') q++; if (*q) q++; } }
    else { ports[0] = 9100; ports[1] = 631; ports[2] = 80; ports[3] = 443; np = 4; }
    Buf b = {0}; b_str(&b, "{\"ok\":true,\"ip\":\""); b_str(&b, ips); b_str(&b, "\",\"tcp\":[");
    for (int i = 0; i < np; i++) { int open = plat_tcp_probe(ip, ports[i], 1000); any |= open; char t[48]; fmt(t, sizeof t, "%s{\"port\":%d,\"open\":%s}", i ? "," : "", ports[i], open ? "true" : "false"); b_str(&b, t); }
    char comm[40]; plat_lock(0); cpy(comm, sizeof comm, g_comm); plat_unlock(0);
    const char *oids[4] = {COL_OID_PAGES, COL_OID_SERIAL, COL_OID_MODEL, COL_OID_SYSDESCR}; SnmpVal v[4]; unsigned char got[4];
    int ans = col_snmp_query(&ip, 1, comm, oids, 4, v, got);
    char t[96]; fmt(t, sizeof t, "],\"reachable\":%s,\"snmp\":{\"answered\":%s,\"counter\":", any ? "true" : "false", ans ? "true" : "false"); b_str(&b, t);
    if (got[0] && v[0].ok && !v[0].is_str && v[0].num >= 0) { fmt(t, sizeof t, "%lld", v[0].num); b_str(&b, t); } else b_str(&b, "null");
    b_str(&b, ",\"serial\":\""); if (got[1] && v[1].ok) b_json(&b, v[1].str, strlen(v[1].str));
    b_str(&b, "\",\"model\":\""); if (got[2] && v[2].ok) b_json(&b, v[2].str, strlen(v[2].str));
    b_str(&b, "\",\"descr\":\""); if (got[3] && v[3].ok) b_json(&b, v[3].str, strlen(v[3].str)); b_str(&b, "\"}}");
    respond(s, 200, "application/json", b.p, b.n, 0); free(b.p);
}
static void api_collector_action(sock_t s, Req *r, const char *which) {      /* install / remove / runnow: each is an elevated copy of this program */
    int code = -1, launched; char reqf[1300];
    if (!strcmp(which, "install")) {
        if (!find(r->body, r->blen, "ack=1")) { json_err(s, "Tick the box to confirm that staff have been told that user names and page counts are recorded."); return; }
        char comm[40], trk[2400], sh[250], today[24]; plat_lock(0); cpy(comm, sizeof comm, g_comm); cpy(trk, sizeof trk, g_tracked); cpy(sh, sizeof sh, g_share); plat_unlock(0);
        plat_now(today, sizeof today); today[10] = 0;
        ColConf c; char err[200]; Buf rq = {0};
        b_str(&rq, "community="); b_str(&rq, comm); b_str(&rq, "\nshare="); b_str(&rq, sh); b_str(&rq, "\nnotice="); b_str(&rq, today); b_str(&rq, "\n");
        for (char *q = trk; *q;) { char *e = strchr(q, ','); if (e) *e = 0; if (*q) { b_str(&rq, "printer="); b_str(&rq, q); b_str(&rq, "\n"); } if (!e) break; q = e + 1; }
        if (!rq.p || !col_conf_parse(rq.p, &c, err, sizeof err)) { free(rq.p); json_err(s, err); return; }
        join(reqf, sizeof reqf, g_data, "collector_request.conf");
        if (!plat_write(reqf, rq.p, rq.n)) { free(rq.p); json_err(s, "Could not write the setup request."); return; }
        free(rq.p);
    }
    plat_lock(0); if (g_col_busy) { plat_unlock(0); json_err(s, "Another collector action is still running."); return; } g_col_busy = 1; plat_unlock(0);
    logf_("SETUP", "collector %s requested (administrator permission needed)", which);
    if (!strcmp(which, "install")) launched = col_elevated("--setup-collector", reqf, &code);
    else if (!strcmp(which, "remove")) launched = col_elevated("--remove-collector", NULL, &code);
    else launched = col_elevated("--collect", NULL, &code);
    plat_lock(0); g_col_busy = 0; plat_unlock(0);
    char rp[1300]; join(rp, sizeof rp, col_base_dir(), "setup_result.txt"); size_t rn = 0; char *res = strcmp(which, "runnow") ? plat_read_tail(rp, 4000, &rn) : NULL;
    Buf b = {0}; char t[80]; fmt(t, sizeof t, "{\"ok\":%s,\"launched\":%s,\"exit\":%d,\"result\":\"", launched && code == 0 ? "true" : "false", launched ? "true" : "false", code); b_str(&b, t);
    if (!launched) b_str(&b, "Administrator permission was not given, or the program could not be started.");
    else if (res) b_json(&b, res, rn);
    else b_str(&b, code == 0 ? "Collected." : "Collection failed. See collector.log in the collector folder.");
    b_str(&b, "\"}"); free(res);
    logf_("SETUP", "collector %s: %s (exit %d)", which, launched ? (code == 0 ? "ok" : "failed") : "not started", code);
    respond(s, 200, "application/json", b.p, b.n, 0); free(b.p);
}
static int date_ok(const char *d) { if (strlen(d) != 10 || d[4] != '-' || d[7] != '-') return 0; for (int i = 0; i < 10; i++) if (i != 4 && i != 7 && (d[i] < '0' || d[i] > '9')) return 0; return 1; }
static void api_audit(sock_t s, Req *r) {                           /* body: from=, to=, cfrom= (dates); returns the collected daily files */
    char from[16] = "", to[16] = "", cfrom[16] = ""; char *p = r->body;
    if (r->blen > 200) { json_err(s, "Rejected."); return; }
    while (*p) {
        char *e = strchr(p, '\n'); if (e) *e = 0; size_t L = strlen(p); if (L && p[L - 1] == '\r') p[L - 1] = 0;
        if (!strncmp(p, "from=", 5) && date_ok(p + 5)) cpy(from, sizeof from, p + 5); else if (!strncmp(p, "to=", 3) && date_ok(p + 3)) cpy(to, sizeof to, p + 3); else if (!strncmp(p, "cfrom=", 6) && date_ok(p + 6)) cpy(cfrom, sizeof cfrom, p + 6);
        if (!e) break;
        p = e + 1;
    }
    if (!from[0] || !to[0]) { json_err(s, "Give a from and to date (YYYY-MM-DD)."); return; }
    if (!cfrom[0]) cpy(cfrom, sizeof cfrom, from);
    char sh[250]; plat_lock(0); cpy(sh, sizeof sh, g_share); plat_unlock(0);
    Buf b = {0}; col_audit_json(sh, from, to, cfrom, &b); respond(s, 200, "application/json", b.p, b.n, 0); free(b.p);
}
static void send_file(sock_t s, const char *path, size_t max, const char *ctype, const char *fallback) {
    size_t n = 0; char *d = plat_read_tail(path, max, &n);
    if (!d) respond(s, 200, ctype, fallback, strlen(fallback), 0); else { respond(s, 200, ctype, d, n, 0); free(d); }
}

static void handle(sock_t s) {
    Req r; plat_recv_timeout(s, 6000);
    if (!read_req(s, &r)) return;
    int post = !strcmp(r.method, "POST"), get = !strcmp(r.method, "GET");
    if (!get && !post) { fail(s, 405, "Method Not Allowed"); goto done; }
    if (!host_ok(&r)) { fail(s, 403, "Forbidden"); goto done; }      /* blocks DNS-rebinding */
    if (get && !strcmp(r.path, "/")) {
        const char *ph = find((const char *)UI_HTML, UI_HTML_LEN, "__TOKEN__"); Buf b = {0};
        if (ph) { b_add(&b, UI_HTML, (size_t)(ph - (const char *)UI_HTML)); b_str(&b, g_token); b_add(&b, ph + 9, UI_HTML_LEN - (size_t)(ph + 9 - (const char *)UI_HTML)); }
        else b_add(&b, UI_HTML, UI_HTML_LEN);
        respond(s, 200, "text/html", b.p, b.n, 1); free(b.p); goto done;
    }
    if (!cteq(r.token, g_token)) { fail(s, 403, "Forbidden"); goto done; }
    if (post && r.origin[0] && !cteq(r.origin + (strncmp(r.origin, "http://", 7) ? 0 : 7), g_ownhost[0]) &&
        !cteq(r.origin + (strncmp(r.origin, "http://", 7) ? 0 : 7), g_ownhost[1])) { fail(s, 403, "Forbidden"); goto done; }
    g_last = plat_ms();
    if (get && !strcmp(r.path, "/api/ping")) { respond(s, 200, "application/json", "{}", 2, 0); }
    else if (get && !strcmp(r.path, "/api/status")) {
        Buf b = {0}; b_str(&b, "{\"version\":\"" VERSION "\",\"engine\":"); b_str(&b, plat_exists(g_eng) ? "true" : "false");
        b_str(&b, ",\"database\":"); b_str(&b, plat_exists(g_db) ? "true" : "false"); b_str(&b, ",\"enginePath\":\"");
        b_json(&b, g_eng, strlen(g_eng)); b_str(&b, "\",\"dataPath\":\""); b_json(&b, g_data, strlen(g_data)); b_str(&b, "\"}");
        respond(s, 200, "application/json", b.p, b.n, 0); free(b.p);
    }
    else if (get && !strcmp(r.path, "/api/logs")) send_file(s, g_logfile, 300000, "text/plain", "");
    else if (get && !strcmp(r.path, "/api/trace")) send_file(s, g_trace, 300000, "text/plain", "");
    else if (get && !strcmp(r.path, "/api/db")) send_file(s, g_db, 16u * 1024u * 1024u, "application/json", "{}");
    else if (get && !strcmp(r.path, "/api/history")) history_get(s);
    else if (post && !strcmp(r.path, "/api/history")) history_append(s, &r);
    else if (post && !strcmp(r.path, "/api/reset")) api_reset(s, &r);
    else if (get && !strcmp(r.path, "/api/appupdate/status")) api_app_update_status(s);
    else if (post && !strcmp(r.path, "/api/appupdate/check")) api_app_update(s, &r, "check");
    else if (post && !strcmp(r.path, "/api/appupdate/stage")) api_app_update(s, &r, "stage");
    else if (post && !strcmp(r.path, "/api/appupdate/install")) api_app_update(s, &r, "install");
    else if (post && !strcmp(r.path, "/api/appupdate/token")) api_app_update(s, &r, "token");
    else if (post && !strcmp(r.path, "/api/appupdate/preferences")) api_app_update(s, &r, "preferences");
    else if (get && !strcmp(r.path, "/api/engineupdate/status")) api_engine_update_status(s);
    else if (post && !strcmp(r.path, "/api/engineupdate/check")) api_engine_update(s, &r, "Check");
    else if (post && !strcmp(r.path, "/api/engineupdate/stage")) api_engine_update(s, &r, "Stage");
    else if (post && !strcmp(r.path, "/api/engineupdate/install")) api_engine_update(s, &r, "Install");
    else if (post && !strcmp(r.path, "/api/log")) {
        if (r.blen > 16384) { json_err(s, "Too long."); goto done; }
        for (size_t i = 0; i < r.blen; i++) if ((unsigned char)r.body[i] < 0x20 && r.body[i] != '\n') r.body[i] = ' ';
        const char *kind = "UI"; char k[8] = {0}; size_t kl = 0, off = 0;
        while (kl < 5 && r.body[kl] >= 'A' && r.body[kl] <= 'Z') kl++;
        if (kl >= 2 && r.body[kl] == ' ') { memcpy(k, r.body, kl); kind = k; off = kl + 1; }
        log_raw(kind, r.body + off, r.blen - off); respond(s, 200, "application/json", "{\"ok\":true}", 11, 0);
    }
    else if (post && !strcmp(r.path, "/api/run")) api_run(s, &r);
    else if (post && !strcmp(r.path, "/api/rangescan")) api_rangescan_start(s, &r);
    else if (get && !strcmp(r.path, "/api/rangescan")) api_rangescan_status(s);
    else if (post && !strcmp(r.path, "/api/rangescan/cancel")) { g_sc.cancel = 1; respond(s, 200, "application/json", "{\"ok\":true}", 11, 0); }
    else if (get && !strcmp(r.path, "/api/settings")) api_settings_get(s);
    else if (post && !strcmp(r.path, "/api/check")) api_check(s, &r);
    else if (get && !strcmp(r.path, "/api/pccheck")) { char sh[250]; plat_lock(0); cpy(sh, sizeof sh, g_share); plat_unlock(0); Buf b = {0}; col_pc_check_json(sh, &b); respond(s, 200, "application/json", b.p, b.n, 0); free(b.p); }
    else if (post && !strcmp(r.path, "/api/collector/install")) api_collector_action(s, &r, "install");
    else if (post && !strcmp(r.path, "/api/collector/remove")) api_collector_action(s, &r, "remove");
    else if (post && !strcmp(r.path, "/api/collector/runnow")) api_collector_action(s, &r, "runnow");
    else if (post && !strcmp(r.path, "/api/audit")) api_audit(s, &r);
    else if (post && !strcmp(r.path, "/api/publish")) {
        char sh[250], err[200]; int copied, failed; plat_lock(0); cpy(sh, sizeof sh, g_share); plat_unlock(0);
        int ok = col_publish(sh, &copied, &failed, err, sizeof err); Buf b = {0}; char t[100]; fmt(t, sizeof t, "{\"ok\":%s,\"copied\":%d,\"failed\":%d,\"error\":\"", ok ? "true" : "false", copied, failed); b_str(&b, t); b_json(&b, err, strlen(err)); b_str(&b, "\"}");
        logf_("AUDIT", "publish to shared folder: %d copied, %d failed", copied, failed); respond(s, 200, "application/json", b.p, b.n, 0); free(b.p);
    }
    else if (get && !strcmp(r.path, "/api/auditmap")) send_file(s, g_mapfile, 200000, "application/json", "{}");
    else if (post && !strcmp(r.path, "/api/auditmap")) {
        const char *q = r.body; while (*q == ' ' || *q == '\n' || *q == '\r' || *q == '\t') q++;
        if (r.blen > 200000 || *q != '{') json_err(s, "Mapping rejected.");
        else if (!plat_write(g_mapfile, r.body, r.blen)) json_err(s, "Could not save the printer mapping.");
        else respond(s, 200, "application/json", "{\"ok\":true}", 11, 0);
    }
    else if (post && !strcmp(r.path, "/api/settings")) api_settings_set(s, &r);
    else fail(s, 404, "Not Found");
done:
    free(r.body);
}

static void drain(sock_t s) {            /* read what the client still sends so closing does not reset the connection */
    char b[4096]; plat_recv_timeout(s, 150);
    for (int i = 0; i < 64; i++) if (plat_recv(s, b, sizeof b) <= 0) break;
}
static void conn_thread(void *arg) {
    sock_t s = (sock_t)(uintptr_t)arg; handle(s); drain(s); plat_close(s);
    plat_lock(0); g_conns--; plat_unlock(0);
}
static void accept_thread(void *arg) {
    sock_t l = (sock_t)(uintptr_t)arg;
    for (;;) {
        sock_t c = plat_accept(l);
        if (c == SOCK_BAD) { plat_sleep(50); continue; }
        plat_lock(0); int busy = g_conns >= 64; if (!busy) g_conns++; plat_unlock(0);
        if (busy || !plat_thread(conn_thread, (void *)(uintptr_t)c)) {
            if (!busy) { plat_lock(0); g_conns--; plat_unlock(0); }
            plat_close(c);
        }
    }
}

/* ------------------------------------------------------------ startup */
static int writable(const char *dir) {
    char t[1300]; if (!join(t, sizeof t, dir, "write.test")) return 0;
    int ok = plat_append(t, "x", 1); plat_remove(t);
    return ok;
}
static void hex_token(void) {
    unsigned char r[20]; static const char h[] = "0123456789abcdef";
    if (!plat_random(r, sizeof r)) { long long t = plat_ms(); for (size_t i = 0; i < sizeof r; i++) r[i] = (unsigned char)(t >> (i % 8 * 8)) ^ (unsigned char)(i * 37); }
    for (size_t i = 0; i < sizeof r; i++) { g_token[i * 2] = h[r[i] >> 4]; g_token[i * 2 + 1] = h[r[i] & 15]; }
    g_token[40] = 0;
}

int erp_main(void) {
    char tmp[1300], url[96], env[16];
    { int rc = col_main(); if (rc >= 0) return rc; }                          /* headless modes: --collect, --setup-collector, --remove-collector */
    cpy(g_dir, sizeof g_dir, plat_exe_dir());
    char e2[1100]; if (plat_getenv("ERP_DIR", e2, sizeof e2)) cpy(g_dir, sizeof g_dir, e2);     /* test hook */
    join(g_engdir, sizeof g_engdir, g_dir, "engine"); join(g_eng, sizeof g_eng, g_engdir, EWR_NAME);
    join(g_db, sizeof g_db, g_engdir, "database.json"); join(g_trace, sizeof g_trace, g_engdir, "ewr_trace.log");
    join(g_data, sizeof g_data, g_dir, "data"); plat_mkdir(g_data);
    if (!writable(g_data)) { join(g_data, sizeof g_data, plat_fallback_dir(), "EpsonResetterPro"); plat_mkdir(g_data); }
    join(g_logfile, sizeof g_logfile, g_data, "activity.log"); join(g_histfile, sizeof g_histfile, g_data, "history.json"); join(g_mapfile, sizeof g_mapfile, g_data, "audit_map.json");
    join(g_setfile, sizeof g_setfile, g_data, "settings.json"); join(g_portfile, sizeof g_portfile, g_data, "port.txt"); join(g_profile, sizeof g_profile, g_data, "window");
    join(g_attemptdir, sizeof g_attemptdir, g_data, "attempts"); plat_mkdir(g_attemptdir);
    if (!plat_single_instance()) {                                   /* already running: just open another window */
        size_t n = 0; char *p = plat_read_tail(g_portfile, 16, &n);
        if (p) { fmt(url, sizeof url, "http://127.0.0.1:%d/", atoi(p)); free(p); plat_open_ui(url, g_profile); }
        return 0;
    }
    g_logbytes = plat_size(g_logfile); if (g_logbytes < 0) g_logbytes = 0;
    if (!plat_net_init()) { plat_fatal("Windows networking could not be started."); return 1; }
    hex_token();
    settings_load();
    if (plat_getenv("ERP_IDLE_MS", env, sizeof env)) g_idle = atoi(env);              /* test hooks */
    if (plat_getenv("ERP_RUN_TIMEOUT_MS", env, sizeof env)) g_runto = atoi(env);
    if (plat_getenv("ERP_PORT", env, sizeof env)) g_port = atoi(env);
    if (plat_getenv("ERP_SNMP_PORT", env, sizeof env) && atoi(env) > 0 && atoi(env) < 65536) col_snmp_port = atoi(env);
    if (plat_getenv("ERP_SNMP_TEST", env, sizeof env)) col_allow_loop = 1;
    sock_t l = plat_listen_local(&g_port);
    if (l == SOCK_BAD) { plat_fatal("Could not open a local port. Close other copies and try again."); return 1; }
    fmt(g_ownhost[0], sizeof g_ownhost[0], "127.0.0.1:%d", g_port); fmt(g_ownhost[1], sizeof g_ownhost[1], "localhost:%d", g_port);
    fmt(tmp, sizeof tmp, "%d", g_port); plat_write(g_portfile, tmp, strlen(tmp));
    g_last = plat_ms();
    logf_("START", "Epson Resetter Pro " VERSION " on port %d. Engine: %s (%s)", g_port, g_eng, plat_exists(g_eng) ? "found" : "MISSING");
    if (!plat_thread(accept_thread, (void *)(uintptr_t)l)) { plat_fatal("Could not start the local service."); return 1; }
    fmt(url, sizeof url, "http://127.0.0.1:%d/", g_port);
    if (!plat_getenv("ERP_NOUI", env, sizeof env)) {
        if (!plat_open_ui(url, g_profile)) logf_("WARN", "no Edge/Chrome app window available; opened the default browser");
    }
    while ((!g_shutdown && plat_ms() - g_last < g_idle) || g_busy || g_app_update_busy) plat_sleep(500);
    logf_("STOP", "window closed");
    plat_write(g_portfile, "0", 1);
    return 0;
}
