/* Print-audit data collection. See collect.h.
 *
 * Privacy rule enforced in code, not just in documentation: of a print event (ID 307) this file only ever reads
 * the time, user, printer (queue), port and page count. The document name field (Param2) is never read, so it
 * cannot reach any file this program writes. tests/test_collect.c and tests/test_host.py check this with a
 * planted document name.
 */
#include "collect.h"
#include "plat.h"

int col_snmp_port = 161, col_allow_loop = 0;

static char g_base[1100], g_audit[1200], g_conffile[1200], g_statusfile[1200], g_logfile[1200], g_pc[24];
static int g_init;

static void mkdirs(const char *path) {
    char t[1300]; cpy(t, sizeof t, path);
    for (char *p = t + 1; *p; p++) if (*p == '/' || *p == '\\') { char c = *p; *p = 0; plat_mkdir(t); *p = c; }
    plat_mkdir(t);
}
static void col_init(void) {
    char e[1100], env[32];
    if (g_init) return;
    g_init = 1;
    if (plat_getenv("ERP_CDIR", e, sizeof e)) cpy(g_base, sizeof g_base, e);                          /* test hook */
    else {
        char pd[900];
        if (!plat_getenv("ProgramData", pd, sizeof pd)) cpy(pd, sizeof pd, "C:\\ProgramData");
        join(g_base, sizeof g_base, pd, "EpsonResetterPro");
    }
    join(g_audit, sizeof g_audit, g_base, "audit"); join(g_conffile, sizeof g_conffile, g_base, "collector.conf");
    join(g_statusfile, sizeof g_statusfile, g_base, "status.txt"); join(g_logfile, sizeof g_logfile, g_base, "collector.log");
    if (!plat_getenv("COMPUTERNAME", e, sizeof e) || !e[0]) cpy(e, sizeof e, "PC");
    size_t k = 0;                                                                                       /* file-name safe: letters, digits, '-' */
    for (size_t i = 0; e[i] && k < 15; i++) { char c = e[i]; if (c == '_') c = '-'; if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') g_pc[k++] = c; }
    if (!k) cpy(g_pc, sizeof g_pc, "PC"); else g_pc[k] = 0;
    if (plat_getenv("ERP_SNMP_PORT", env, sizeof env) && atoi(env) > 0 && atoi(env) < 65536) col_snmp_port = atoi(env);
    if (plat_getenv("ERP_SNMP_TEST", env, sizeof env)) col_allow_loop = 1;
}
const char *col_base_dir(void) { col_init(); return g_base; }

static void col_log(const char *f, ...) {
    char m[1400], ts[24]; va_list ap; va_start(ap, f); VSN(m, sizeof m, f, ap); va_end(ap); m[sizeof m - 1] = 0;
    plat_now(ts, sizeof ts); Buf b = {0}; b_str(&b, "["); b_str(&b, ts); b_str(&b, "] "); b_str(&b, m); b_str(&b, "\r\n");
    if (plat_size(g_logfile) > 1000000) { char old[1210]; fmt(old, sizeof old, "%s.old", g_logfile); plat_rename_over(g_logfile, old); }
    if (b.p) plat_append(g_logfile, b.p, b.n);
    free(b.p);
}

/* ------------------------------------------------------------ time */
static long long days_from_civil(int y, unsigned m, unsigned d) {
    y -= m <= 2; long long era = (y >= 0 ? y : y - 399) / 400; unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long long)doe - 719468;
}
static void civil_from_days(long long z, int *y, int *m, int *d) {
    z += 719468; long long era = (z >= 0 ? z : z - 146096) / 146097; unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365; long long yy = (long long)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153, dd = doy - (153 * mp + 2) / 5 + 1, mm = mp < 10 ? mp + 3 : mp - 9;
    *y = (int)(yy + (mm <= 2)); *m = (int)mm; *d = (int)dd;
}
static int dig(const char *s, int n) { int v = 0; for (int i = 0; i < n; i++) { if (s[i] < '0' || s[i] > '9') return -1; v = v * 10 + (s[i] - '0'); } return v; }
long long col_iso_to_epoch(const char *s) {
    if (strlen(s) < 19 || s[4] != '-' || s[7] != '-' || (s[10] != 'T' && s[10] != ' ') || s[13] != ':' || s[16] != ':') return -1;
    int y = dig(s, 4), mo = dig(s + 5, 2), d = dig(s + 8, 2), h = dig(s + 11, 2), mi = dig(s + 14, 2), se = dig(s + 17, 2);
    if (y < 1970 || y > 2200 || mo < 1 || mo > 12 || d < 1 || d > 31 || h < 0 || h > 23 || mi < 0 || mi > 59 || se < 0 || se > 60) return -1;
    return days_from_civil(y, (unsigned)mo, (unsigned)d) * 86400 + h * 3600 + mi * 60 + se;
}
void col_epoch_to_iso(long long e, char *o, size_t cap) {
    long long days = e >= 0 ? e / 86400 : -((-e + 86399) / 86400); long long rem = e - days * 86400; int y, m, d;
    civil_from_days(days, &y, &m, &d);
    fmt(o, cap, "%04d-%02d-%02dT%02d:%02d:%02d.000Z", y, m, d, (int)(rem / 3600), (int)(rem % 3600 / 60), (int)(rem % 60));
}
void col_local_date(long long e, char *o, size_t cap) { int y, mo, d, h, mi, s; plat_local_from_epoch(e, &y, &mo, &d, &h, &mi, &s); fmt(o, cap, "%04d-%02d-%02d", y, mo, d); }

/* ------------------------------------------------------------ print log events */
static int xml_text(const char *seg, size_t n, const char *tag, char *out, size_t cap) {      /* text of <tag>...</tag>, entities decoded, control characters -> space */
    char open[24], close[24]; fmt(open, sizeof open, "<%s>", tag); fmt(close, sizeof close, "</%s>", tag);
    const char *p = find(seg, n, open); if (!p) return 0;
    p += strlen(open); const char *e = find(p, n - (size_t)(p - seg), close); if (!e) return 0;
    size_t k = 0;
    for (const char *q = p; q < e && k + 4 < cap; q++) {
        unsigned char c = (unsigned char)*q;
        if (c == '&') {
            const char *semi = memchr(q, ';', (size_t)(e - q)); size_t L = semi ? (size_t)(semi - q) : 0;
            if (L >= 3 && L <= 10) {
                unsigned cp = 0; int ok = 1;
                if (!strncmp(q, "&amp;", 5)) cp = '&'; else if (!strncmp(q, "&lt;", 4)) cp = '<'; else if (!strncmp(q, "&gt;", 4)) cp = '>';
                else if (!strncmp(q, "&quot;", 6)) cp = '"'; else if (!strncmp(q, "&apos;", 6)) cp = '\'';
                else if (q[1] == '#') {
                    int hex = q[2] == 'x' || q[2] == 'X';
                    for (const char *h = q + (hex ? 3 : 2); h < semi; h++) {
                        int v = *h >= '0' && *h <= '9' ? *h - '0' : hex && *h >= 'a' && *h <= 'f' ? *h - 'a' + 10 : hex && *h >= 'A' && *h <= 'F' ? *h - 'A' + 10 : -1;
                        if (v < 0) { ok = 0; break; } cp = cp * (hex ? 16u : 10u) + (unsigned)v; if (cp > 0x10ffff) { ok = 0; break; }
                    }
                } else ok = 0;
                if (ok) {
                    if (cp < 0x20 || cp == 0x7f) cp = ' ';
                    if (cp < 0x80) out[k++] = (char)cp;
                    else if (cp < 0x800) { out[k++] = (char)(0xc0 | cp >> 6); out[k++] = (char)(0x80 | (cp & 63)); }
                    else if (cp < 0x10000) { out[k++] = (char)(0xe0 | cp >> 12); out[k++] = (char)(0x80 | (cp >> 6 & 63)); out[k++] = (char)(0x80 | (cp & 63)); }
                    else { out[k++] = (char)(0xf0 | cp >> 18); out[k++] = (char)(0x80 | (cp >> 12 & 63)); out[k++] = (char)(0x80 | (cp >> 6 & 63)); out[k++] = (char)(0x80 | (cp & 63)); }
                    q = semi; continue;
                }
            }
        }
        out[k++] = (c < 0x20 || c == 0x7f) ? ' ' : (char)c;
    }
    out[k] = 0;
    while (k && out[k - 1] == ' ') out[--k] = 0;
    size_t lead = 0; while (out[lead] == ' ') lead++;
    if (lead) memmove(out, out + lead, strlen(out + lead) + 1);
    utf8_clean(out, strlen(out));
    return 1;
}
static void one_event(const char *seg, size_t L, ColJobFn fn, void *ctx, int *count) {
    const char *p = find(seg, L, "<EventID"); if (!p) return;
    const char *gt = memchr(p, '>', L - (size_t)(p - seg)); if (!gt) return;
    long id = 0; for (const char *c = gt + 1; c < seg + L && *c >= '0' && *c <= '9' && id < 100000; c++) id = id * 10 + (*c - '0');   /* bounded: no atoi on unterminated data */
    if (id != 307) return;
    p = find(seg, L, "SystemTime="); if (!p || (size_t)(p - seg) + 12 >= L) return;
    char q = p[11], iso[48]; size_t k = 0;
    if (q != '\'' && q != '"') return;
    for (const char *c = p + 12; c < seg + L && *c != q && k < sizeof iso - 1; c++) iso[k++] = *c;
    iso[k] = 0;
    ColJob j; memset(&j, 0, sizeof j); j.t = col_iso_to_epoch(iso); if (j.t < 0) return;
    char pages[24];
    if (!xml_text(seg, L, "Param3", j.user, sizeof j.user) || !xml_text(seg, L, "Param5", j.queue, sizeof j.queue)) return;   /* user, printer */
    xml_text(seg, L, "Param6", j.port, sizeof j.port);                                                                       /* port */
    if (xml_text(seg, L, "Param8", pages, sizeof pages)) { long v = 0; for (const char *c = pages; *c >= '0' && *c <= '9' && v < 10000000; c++) v = v * 10 + (*c - '0'); j.pages = v; }
    /* Param2 (the document name) is deliberately never read. */
    (*count)++; fn(&j, ctx);
}
int col_parse_events(const char *xml, size_t n, ColJobFn fn, void *ctx) {
    int count = 0; size_t i = 0;
    while (i < n) {
        const char *s = find(xml + i, n - i, "<Event"); if (!s) break;
        size_t at = (size_t)(s - xml);
        if (at + 7 > n) break;
        char c = s[6];
        if (!(c == ' ' || c == '>' || c == '\t' || c == '\r' || c == '\n')) { i = at + 6; continue; }       /* <EventID, <EventData, ... are not event starts */
        const char *e = find(s, n - at, "</Event>"); size_t L = e ? (size_t)(e - s) : n - at;
        one_event(s, L, fn, ctx, &count);
        if (!e) break;
        i = at + L + 8;
    }
    return count;
}

/* ------------------------------------------------------------ SNMP, many printers at once */
#define QMAX_IPS 1000
#define QMAX_OIDS 8
static void q_handle(const unsigned char *p, int n, uint32_t from, const uint32_t *ips, int nip, int noid, SnmpVal *out, unsigned char *got) {
    int i = -1; for (int k = 0; k < nip; k++) if (ips[k] == from) { i = k; break; }
    if (i < 0) return;
    for (int j = 0; j < noid; j++) {
        SnmpVal v;
        if (got[i * noid + j]) continue;
        if (snmp_parse_response(p, (size_t)n, (int32_t)(i * QMAX_OIDS + j + 1), &v)) { out[i * noid + j] = v; got[i * noid + j] = 1; return; }
    }
}
int col_snmp_query(const uint32_t *ips, int nip, const char *comm, const char *const *oids, int noid, SnmpVal *out, unsigned char *got) {
    if (nip <= 0 || noid <= 0 || nip > QMAX_IPS || noid > QMAX_OIDS) return 0;
    memset(out, 0, sizeof(SnmpVal) * (size_t)(nip * noid)); memset(got, 0, (size_t)(nip * noid));
    sock_t s = plat_udp_open(); if (s == SOCK_BAD) return 0;
    unsigned char pkt[SNMP_MAX_PKT], buf[2048];
    for (int attempt = 0; attempt < 2; attempt++) {                  /* second attempt: the first packet to a host is often lost while its MAC address is looked up */
        int pending = 0;
        for (int i = 0; i < nip; i++) for (int j = 0; j < noid; j++) {
            if (got[i * noid + j]) continue;
            size_t n = snmp_build_get(pkt, sizeof pkt, comm, 0, (int32_t)(i * QMAX_OIDS + j + 1), oids[j]);
            if (n) plat_udp_send(s, ips[i], col_snmp_port, pkt, (int)n);
            if (++pending % 32 == 0) { uint32_t f; int k; while ((k = plat_udp_recv(s, buf, sizeof buf, &f, 20)) > 0) q_handle(buf, k, f, ips, nip, noid, out, got); }
        }
        if (!pending) break;
        long long end = plat_ms() + 1500;
        for (;;) {
            int all = 1; for (int k = 0; k < nip * noid; k++) if (!got[k]) { all = 0; break; }
            long long left = end - plat_ms(); if (all || left <= 0) break;
            uint32_t f = 0; int k = plat_udp_recv(s, buf, sizeof buf, &f, left > 100 ? 100 : (int)left);
            if (k > 0) q_handle(buf, k, f, ips, nip, noid, out, got); else if (k < 0) plat_sleep(5);
        }
    }
    plat_close(s);
    int answered = 0; for (int i = 0; i < nip; i++) for (int j = 0; j < noid; j++) if (got[i * noid + j]) { answered++; break; }
    return answered;
}

/* ------------------------------------------------------------ configuration */
int col_conf_parse(const char *text, ColConf *c, char *err, size_t ecap) {
    char *t = malloc(strlen(text) + 1); if (!t) { fmt(err, ecap, "Out of memory."); return 0; }
    memcpy(t, text, strlen(text) + 1); memset(c, 0, sizeof *c); cpy(c->community, sizeof c->community, "public"); c->days = 3;
    int ok = 1;
    for (char *ln = t; *ln && ok;) {
        char *e = strchr(ln, '\n'); if (e) *e = 0;
        size_t L = strlen(ln); if (L && ln[L - 1] == '\r') ln[--L] = 0;
        if (L && ln[0] != '#') {
            char *eq = strchr(ln, '='); if (!eq) { fmt(err, ecap, "Bad line in the collector settings."); ok = 0; break; }
            *eq = 0; const char *k = ln, *v = eq + 1;
            if (!strcmp(k, "community")) { if (!snmp_community_ok(v) || strlen(v) >= sizeof c->community) { fmt(err, ecap, "Invalid SNMP community."); ok = 0; } else cpy(c->community, sizeof c->community, v); }
            else if (!strcmp(k, "share")) { if (v[0] && (!path_ok(v) || strlen(v) >= sizeof c->share)) { fmt(err, ecap, "Invalid shared folder path."); ok = 0; } else cpy(c->share, sizeof c->share, v); }
            else if (!strcmp(k, "printer")) {
                uint32_t a;
                if (!parse_ip32(v, &a) || !addr_usable(a, col_allow_loop)) { fmt(err, ecap, "Invalid printer address: %.40s", v); ok = 0; }
                else if (c->nprinters >= COL_MAX_PRINTERS) { fmt(err, ecap, "At most %d printers can be tracked.", COL_MAX_PRINTERS); ok = 0; }
                else { int dup = 0; for (int i = 0; i < c->nprinters; i++) if (c->printers[i] == a) dup = 1; if (!dup) c->printers[c->nprinters++] = a; }
            }
            else if (!strcmp(k, "days")) { int d = atoi(v); if (d < 1 || d > 31) { fmt(err, ecap, "days must be 1 to 31."); ok = 0; } else c->days = d; }
            else if (!strcmp(k, "notice")) { if (strlen(v) > 10 || (v[0] && dig(v, 4) < 0)) { fmt(err, ecap, "Invalid notice date."); ok = 0; } else cpy(c->notice, sizeof c->notice, v); }
            else { fmt(err, ecap, "Unknown collector setting."); ok = 0; }
        }
        if (!e) break;
        ln = e + 1;
    }
    free(t); return ok;
}
void col_conf_text(const ColConf *c, Buf *b) {
    char t[400]; fmt(t, sizeof t, "# Epson Resetter Pro collector settings (written by the setup; edit through the program)\ncommunity=%s\nshare=%s\nnotice=%s\ndays=%d\n", c->community, c->share, c->notice, c->days);
    b_str(b, t);
    for (int i = 0; i < c->nprinters; i++) { char ip[20]; ip_text(c->printers[i], ip, sizeof ip); b_str(b, "printer="); b_str(b, ip); b_str(b, "\n"); }
}
static int conf_load(ColConf *c, char *err, size_t ecap) {
    size_t n = 0; char *d = plat_read_tail(g_conffile, 16384, &n);
    if (!d) { char e2[8]; col_conf_parse("", c, e2, sizeof e2); return 0; }          /* no file: defaults, no printers, no share */
    int ok = col_conf_parse(d, c, err, ecap); free(d); return ok ? 1 : -1;
}

/* ------------------------------------------------------------ tools */
static void sys_tool(const char *name, char *o, size_t cap) {
    char e[400];
    if (plat_getenv("ERP_SYSDIR", e, sizeof e)) { join(o, cap, e, name); return; }                   /* test hook: fake wevtutil / schtasks */
#ifdef APP_WINDOWS
    if (!plat_getenv("SystemRoot", e, sizeof e)) cpy(e, sizeof e, "C:\\Windows");
    fmt(o, cap, "%s\\System32\\%s.exe", e, name);
#else
    join(o, cap, "/usr/bin", name);
#endif
}
static int run_tool(const char *tool, const char *const *argv, int n, char **out, size_t *on, int *code, int ms) {
    char path[600]; sys_tool(tool, path, sizeof path); *out = NULL; *on = 0; *code = -1;
    return plat_run(path, argv, n, NULL, out, on, code, ms);
}
static void first_line(const char *s, size_t n, char *o, size_t cap) {
    size_t k = 0; while (k < n && (s[k] == '\r' || s[k] == '\n' || s[k] == ' ')) k++;
    size_t m = 0; while (k < n && s[k] != '\r' && s[k] != '\n' && m + 1 < cap) o[m++] = s[k++];
    o[m] = 0; utf8_clean(o, m);
}

/* ------------------------------------------------------------ audit files: printlog_<PC>_<date>.csv, counters_<PC>_<date>.csv */
typedef struct { char name[96], date[11]; int kind; long long size, mtime; } FEnt;      /* kind 1 = printlog, 2 = counters */
typedef struct { FEnt *a; int n, cap; } FList;
static int audit_name(const char *name, int *kind, char *date) {
    size_t n = strlen(name); const char *pre; size_t pl;
    if (!strncmp(name, "printlog_", 9)) { *kind = 1; pre = "printlog_"; pl = 9; } else if (!strncmp(name, "counters_", 9)) { *kind = 2; pre = "counters_"; pl = 9; } else return 0;
    (void)pre;
    if (n < pl + 1 + 1 + 10 + 4 || n >= 96 || strcmp(name + n - 4, ".csv")) return 0;
    const char *d = name + n - 4 - 10;
    if (d[-1] != '_' || dig(d, 4) < 0 || d[4] != '-' || dig(d + 5, 2) < 0 || d[7] != '-' || dig(d + 8, 2) < 0) return 0;
    size_t pcl = (size_t)(d - 1 - (name + pl)); if (pcl < 1 || pcl > 15) return 0;
    for (size_t i = 0; i < pcl; i++) { char c = name[pl + i]; if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return 0; }
    memcpy(date, d, 10); date[10] = 0; return 1;
}
static void fl_add(const char *name, long long size, long long mt, void *ctx) {
    FList *l = ctx; FEnt e; memset(&e, 0, sizeof e);
    if (!audit_name(name, &e.kind, e.date)) return;
    cpy(e.name, sizeof e.name, name); e.size = size; e.mtime = mt;
    if (l->n >= l->cap) { int c = l->cap ? l->cap * 2 : 64; FEnt *m = realloc(l->a, (size_t)c * sizeof *m); if (!m) return; l->a = m; l->cap = c; }
    l->a[l->n++] = e;
}
static int fl_find(const FList *l, const char *name) { for (int i = 0; i < l->n; i++) if (!strcmp(l->a[i].name, name)) return i; return -1; }

int col_publish(const char *share, int *copied, int *failed, char *err, size_t ecap) {
    col_init(); *copied = *failed = 0; err[0] = 0;
    if (!share || !path_ok(share)) { fmt(err, ecap, "No valid shared folder is set."); return 0; }
    FList loc = {0}, rem = {0};
    if (!plat_list_dir(g_audit, fl_add, &loc)) { free(loc.a); return 1; }               /* nothing collected on this PC yet */
    mkdirs(share);
    if (!plat_list_dir(share, fl_add, &rem)) { fmt(err, ecap, "The shared folder cannot be opened."); free(loc.a); free(rem.a); return 0; }
    for (int i = 0; i < loc.n; i++) {
        int k = fl_find(&rem, loc.a[i].name);
        if (k >= 0 && rem.a[k].size == loc.a[i].size && rem.a[k].mtime >= loc.a[i].mtime) continue;       /* already there and not older */
        char src[1300], dst[1300]; size_t n = 0; join(src, sizeof src, g_audit, loc.a[i].name); join(dst, sizeof dst, share, loc.a[i].name);
        char *d = plat_read_tail(src, 2u * 1024 * 1024, &n);
        if (d && plat_write(dst, d, n)) (*copied)++; else { (*failed)++; fmt(err, ecap, "Could not copy %.60s", loc.a[i].name); }
        free(d);
    }
    free(loc.a); free(rem.a); return *failed == 0;
}

/* ------------------------------------------------------------ the collector */
typedef struct { char date[11], queue[160], port[96], user[96]; long jobs, pages; } Agg;
typedef struct { Agg *a; int n, cap; char d0[11]; } AggSet;
static void on_job(const ColJob *j, void *ctx) {
    AggSet *s = ctx; char d[11]; col_local_date(j->t, d, sizeof d);
    if (strcmp(d, s->d0) <= 0) return;                         /* the oldest day is only partly covered: not written */
    for (int i = 0; i < s->n; i++) { Agg *g = &s->a[i]; if (!strcmp(g->date, d) && !strcmp(g->queue, j->queue) && !strcmp(g->port, j->port) && !strcmp(g->user, j->user)) { g->jobs++; g->pages += j->pages; return; } }
    if (s->n >= s->cap) { int c = s->cap ? s->cap * 2 : 128; Agg *m = realloc(s->a, (size_t)c * sizeof *m); if (!m) return; s->a = m; s->cap = c; }
    Agg *g = &s->a[s->n++]; memset(g, 0, sizeof *g); cpy(g->date, sizeof g->date, d); cpy(g->queue, sizeof g->queue, j->queue); cpy(g->port, sizeof g->port, j->port); cpy(g->user, sizeof g->user, j->user);
    g->jobs = 1; g->pages = j->pages;
}
static int query_window(long long a, long long b, AggSet *s, int *events, int depth) {
    char ia[40], ib[40], q[260]; col_epoch_to_iso(a, ia, sizeof ia); col_epoch_to_iso(b, ib, sizeof ib);
    fmt(q, sizeof q, "/q:*[System[(EventID=307) and TimeCreated[@SystemTime>='%s' and @SystemTime<'%s']]]", ia, ib);
    const char *argv[4] = {"qe", COL_LOG, q, "/f:xml"}; char *out; size_t n; int code;
    if (!run_tool("wevtutil", argv, 4, &out, &n, &code, 120000) || code != 0) {
        char l[200]; first_line(out ? out : "", n, l, sizeof l); col_log("ERR  wevtutil failed for %s .. %s (exit %d) %s", ia, ib, code, l); free(out); return 0;
    }
    if (n >= 8u * 1024 * 1024 - 70000) {                                                   /* output hit the 8 MB capture limit: ask for smaller pieces */
        free(out);
        if (b - a > 60 && depth < 14) { long long mid = a + (b - a) / 2; return query_window(a, mid, s, events, depth + 1) && query_window(mid, b, s, events, depth + 1); }
        col_log("ERR  too many print events in %s .. %s to read safely", ia, ib); return 0;
    }
    *events += col_parse_events(out, n, on_job, s); free(out); return 1;
}
static int agg_cmp(const Agg *x, const Agg *y) { int c = strcmp(x->queue, y->queue); if (c) return c; c = strcmp(x->port, y->port); if (c) return c; return strcmp(x->user, y->user); }
static void csv_field(Buf *b, const char *s) {
    int q = 0; for (const char *c = s; *c; c++) if (*c == ',' || *c == '"' || *c == '\n' || *c == '\r') q = 1;
    if (!q) { b_str(b, s); return; }
    b_str(b, "\""); for (const char *c = s; *c; c++) { if (*c == '"') b_str(b, "\"\""); else if (*c == '\n' || *c == '\r') b_str(b, " "); else b_add(b, c, 1); } b_str(b, "\"");
}
static int write_day(const AggSet *s, const char *date) {
    Buf b = {0}; int idx[4096], n = 0;
    b_str(&b, "date,pc,queue,port,user,jobs,pages\n");
    for (int i = 0; i < s->n && n < 4096; i++) if (!strcmp(s->a[i].date, date)) {            /* insertion sort by queue, port, user */
        int j = n++; while (j > 0 && agg_cmp(&s->a[idx[j - 1]], &s->a[i]) > 0) { idx[j] = idx[j - 1]; j--; } idx[j] = i;
    }
    for (int k = 0; k < n; k++) {
        const Agg *g = &s->a[idx[k]]; char num[48];
        b_str(&b, date); b_str(&b, ","); csv_field(&b, g_pc); b_str(&b, ","); csv_field(&b, g->queue); b_str(&b, ","); csv_field(&b, g->port); b_str(&b, ","); csv_field(&b, g->user);
        fmt(num, sizeof num, ",%ld,%ld\n", g->jobs, g->pages); b_str(&b, num);
    }
    char name[120], path[1300]; fmt(name, sizeof name, "printlog_%s_%s.csv", g_pc, date); join(path, sizeof path, g_audit, name);
    int ok = b.p && plat_write(path, b.p, b.n); free(b.p); return ok;
}
static void collect_counters(const ColConf *c, int *okn) {
    *okn = 0; if (!c->nprinters) return;
    const char *oids[3] = {COL_OID_PAGES, COL_OID_SERIAL, COL_OID_MODEL}; int N = c->nprinters;
    SnmpVal *v = malloc(sizeof(SnmpVal) * (size_t)(N * 3)); unsigned char *got = malloc((size_t)(N * 3));
    if (!v || !got) { free(v); free(got); return; }
    col_snmp_query(c->printers, N, c->community, oids, 3, v, got);
    long long now = plat_epoch(); char date[11], name[120], path[1300]; int y, mo, d, h, mi, se; plat_local_from_epoch(now, &y, &mo, &d, &h, &mi, &se);
    fmt(date, sizeof date, "%04d-%02d-%02d", y, mo, d); fmt(name, sizeof name, "counters_%s_%s.csv", g_pc, date); join(path, sizeof path, g_audit, name);
    if (plat_size(path) < 0) plat_append(path, "date,time,ip,model,serial,counter\n", 34);
    for (int i = 0; i < N; i++) {
        char ip[20]; ip_text(c->printers[i], ip, sizeof ip);
        if (!(got[i * 3] && v[i * 3].ok && !v[i * 3].is_str && v[i * 3].num >= 0)) { col_log("WARN no page counter from %s (no answer, wrong community, or the printer does not offer it)", ip); continue; }
        Buf b = {0}; char t[64]; fmt(t, sizeof t, "%s,%02d:%02d:%02d,", date, h, mi, se); b_str(&b, t); b_str(&b, ip); b_str(&b, ",");
        csv_field(&b, got[i * 3 + 2] && v[i * 3 + 2].ok ? v[i * 3 + 2].str : ""); b_str(&b, ","); csv_field(&b, got[i * 3 + 1] && v[i * 3 + 1].ok ? v[i * 3 + 1].str : "");
        fmt(t, sizeof t, ",%lld\n", v[i * 3].num); b_str(&b, t);
        if (b.p && plat_append(path, b.p, b.n)) (*okn)++;
        free(b.p);
    }
    free(v); free(got);
}
static int col_collect(int days) {
    ColConf c; char err[200]; int st = conf_load(&c, err, sizeof err);
    if (st < 0) { col_log("ERR  collector settings are invalid: %s", err); return 2; }
    if (days < 1 || days > 31) days = c.days;
    mkdirs(g_base); mkdirs(g_audit);
    if (!plat_exists(g_audit)) { col_log("ERR  cannot create %s", g_audit); return 2; }
    long long now = plat_epoch(), t0 = now - (long long)(days + 1) * 86400; AggSet s; memset(&s, 0, sizeof s); col_local_date(t0, s.d0, sizeof s.d0);
    int events = 0, ok = 1;
    for (long long a = t0; a < now + 300 && ok; a += 21600) ok = query_window(a, a + 21600, &s, &events, 0);      /* 6-hour pieces; split further if a piece is huge */
    int written = 0;
    if (ok) {
        char seen[40][11]; int ns = 0;
        for (long long k = 0; k <= (long long)(days + 2) * 2; k++) {
            char d[11]; col_local_date(now - k * 43200, d, sizeof d);
            if (strcmp(d, s.d0) <= 0) continue;
            int dup = 0; for (int i = 0; i < ns; i++) if (!strcmp(seen[i], d)) dup = 1;
            if (dup || ns >= 40) continue;
            cpy(seen[ns++], 11, d); if (write_day(&s, d)) written++; else { col_log("ERR  could not write the summary for %s", d); ok = 0; }
        }
    }
    free(s.a);
    int cok = 0; collect_counters(&c, &cok);
    int pub = -1, copied = 0, failed = 0;
    if (c.share[0]) { char e2[200]; pub = col_publish(c.share, &copied, &failed, e2, sizeof e2); if (!pub) col_log("WARN shared folder: %s", e2); }
    char ts[24], line[300]; plat_now(ts, sizeof ts);
    fmt(line, sizeof line, "%s|%s|days=%d events=%d files=%d counters=%d/%d share=%s", ts, ok ? "OK" : "FAILED", days, events, written, cok, c.nprinters, pub < 0 ? "none" : pub ? "ok" : "FAILED");
    plat_write(g_statusfile, line, strlen(line));
    col_log("%s %s", ok ? "RUN  collected:" : "ERR  collection failed:", line + 20);
    return ok ? 0 : 2;
}

/* ------------------------------------------------------------ elevated setup / removal */
static int step(Buf *res, const char *label, const char *tool, const char *const *argv, int n) {
    char *out; size_t on; int code; int ran = run_tool(tool, argv, n, &out, &on, &code, 60000);
    char l[200]; first_line(out ? out : "", on, l, sizeof l); free(out);
    char t[400]; fmt(t, sizeof t, "%s: %s%s%s\n", label, ran && code == 0 ? "OK" : "FAILED", ran && code == 0 ? "" : " ", ran && code == 0 ? "" : l);
    b_str(res, t); return ran && code == 0;
}
static int finish(Buf *res, int ok) {
    b_str(res, ok ? "RESULT OK\n" : "RESULT FAILED\n"); char p[1300]; join(p, sizeof p, g_base, "setup_result.txt");
    if (res->p) plat_write(p, res->p, res->n);
    col_log("%s", ok ? "SETUP completed" : "SETUP failed (see setup_result.txt)"); free(res->p); return ok ? 0 : 1;
}
static int col_setup(const char *reqfile) {
    Buf res = {0}; ColConf c; char err[200]; size_t n = 0;
    mkdirs(g_base);
    if (!path_ok(reqfile)) { b_str(&res, "The request file path is not valid.\n"); return finish(&res, 0); }
    char *d = plat_read_tail(reqfile, 16384, &n);
    if (!d) { b_str(&res, "The request file could not be read.\n"); return finish(&res, 0); }
    plat_remove(reqfile);
    int ok = col_conf_parse(d, &c, err, sizeof err); free(d);
    if (!ok) { b_str(&res, err); b_str(&res, "\n"); return finish(&res, 0); }
    if (!c.notice[0]) { b_str(&res, "Refused: staff must be told that user names and page counts are recorded (the notice must be acknowledged before installing).\n"); return finish(&res, 0); }
    mkdirs(g_audit);
    Buf cf = {0}; col_conf_text(&c, &cf);
    if (!cf.p || !plat_write(g_conffile, cf.p, cf.n)) { free(cf.p); b_str(&res, "Could not write the collector settings.\n"); return finish(&res, 0); }
    free(cf.p); b_str(&res, "Collector settings saved: OK\n");
    char ms[40]; fmt(ms, sizeof ms, "/ms:%d", COL_LOG_BYTES);
    const char *w[5] = {"sl", COL_LOG, "/e:true", ms, "/rt:false"};
    ok = step(&res, "Print log enabled, size 50 MB, oldest events overwritten", "wevtutil", w, 5);
    char tr[1400]; fmt(tr, sizeof tr, "\"%s\" --collect", plat_exe_path());
    const char *t1[] = {"/create", "/tn", COL_TASK_DAILY, "/tr", tr, "/sc", "daily", "/st", "23:55", "/ru", "SYSTEM", "/rl", "HIGHEST", "/f"};
    ok = step(&res, "Daily task (23:55, SYSTEM)", "schtasks", t1, 14) && ok;
    const char *t2[] = {"/create", "/tn", COL_TASK_START, "/tr", tr, "/sc", "onstart", "/ru", "SYSTEM", "/rl", "HIGHEST", "/f"};
    ok = step(&res, "Start-up task (catches up after the PC was off)", "schtasks", t2, 12) && ok;
    if (ok) { int rc = col_collect(c.days); b_str(&res, rc == 0 ? "First collection: OK\n" : "First collection: FAILED (see collector.log)\n"); ok = rc == 0; }
    col_log("SETUP staff notice acknowledged %s; printers tracked: %d; share: %s", c.notice, c.nprinters, c.share[0] ? "yes" : "no");
    return finish(&res, ok);
}
static int col_remove(void) {
    Buf res = {0}; mkdirs(g_base);
    const char *a[] = {"/delete", "/tn", COL_TASK_DAILY, "/f"}; const char *b[] = {"/delete", "/tn", COL_TASK_START, "/f"};
    int ok = step(&res, "Daily task removed", "schtasks", a, 4); ok = step(&res, "Start-up task removed", "schtasks", b, 4) && ok;
    b_str(&res, "Collected files and the print log setting are left in place.\n"); return finish(&res, ok);
}

int col_elevated(const char *mode, const char *arg, int *exitcode) {
    const char *av[2] = {mode, arg}; int ok = plat_run_elevated(plat_exe_path(), av, arg ? 2 : 1, exitcode, 300000);
    return ok;
}
int col_main(void) {
    int n = plat_argc(); if (n < 2) return -1;
    const char *a = plat_arg(1); if (strncmp(a, "--", 2)) return -1;
    col_init(); plat_net_init();
    if (!strcmp(a, "--collect")) { int days = 0; if (n >= 4 && !strcmp(plat_arg(2), "--days")) days = atoi(plat_arg(3)); mkdirs(g_base); return col_collect(days); }
    if (!strcmp(a, "--setup-collector") && n >= 3) return col_setup(plat_arg(2));
    if (!strcmp(a, "--remove-collector")) return col_remove();
    return 64;
}

/* ------------------------------------------------------------ for the local server */
void col_pc_check_json(const char *share, Buf *b) {
    col_init(); char *out; size_t on; int code; char l[200]; ColConf c; char err[120];
    b_str(b, "{\"pc\":\""); b_json(b, g_pc, strlen(g_pc)); b_str(b, "\",");
    const char *g[2] = {"gl", COL_LOG};                                                                  /* is the print log on, and how big? */
    if (run_tool("wevtutil", g, 2, &out, &on, &code, 15000) && code == 0) {
        const char *e = find(out, on, "enabled:"); const char *m = find(out, on, "maxSize:");
        b_str(b, "\"logEnabled\":"); b_str(b, e && find(e, on - (size_t)(e - out), "true") && find(e, on - (size_t)(e - out), "true") < e + 20 ? "true" : "false");
        b_str(b, ",\"logMaxBytes\":"); { long long v = 0; if (m) for (const char *q = m + 8; q < out + on && (*q == ' ' || (*q >= '0' && *q <= '9')); q++) if (*q != ' ') v = v * 10 + (*q - '0'); char t[32]; fmt(t, sizeof t, "%lld", v); b_str(b, t); }
        b_str(b, ",\"logError\":\"\",");
    } else { first_line(out ? out : "", on, l, sizeof l); b_str(b, "\"logEnabled\":null,\"logMaxBytes\":0,\"logError\":\""); b_json(b, l, strlen(l)); b_str(b, "\","); }
    free(out);
    const char *tn[2] = {COL_TASK_DAILY, COL_TASK_START}; const char *key[2] = {"taskDaily", "taskStartup"};
    for (int i = 0; i < 2; i++) {
        const char *q[3] = {"/query", "/tn", tn[i]}; int ran = run_tool("schtasks", q, 3, &out, &on, &code, 15000); free(out);
        b_str(b, "\""); b_str(b, key[i]); b_str(b, "\":"); b_str(b, !ran ? "null" : code == 0 ? "true" : "false"); b_str(b, ",");
    }
    int st = conf_load(&c, err, sizeof err);
    char t[160]; fmt(t, sizeof t, "\"configured\":%s,\"printers\":%d,\"notice\":\"", st > 0 ? "true" : "false", st > 0 ? c.nprinters : 0); b_str(b, t);
    if (st > 0) b_json(b, c.notice, strlen(c.notice));
    b_str(b, "\",\"collectorShare\":\""); if (st > 0) b_json(b, c.share, strlen(c.share));
    size_t sn = 0; char *sd = plat_read_tail(g_statusfile, 400, &sn);
    b_str(b, "\",\"status\":\""); if (sd) b_json(b, sd, sn); free(sd);
    FList fl = {0}; int readable = plat_list_dir(g_audit, fl_add, &fl); char newest[11] = "";
    for (int i = 0; i < fl.n; i++) if (strcmp(fl.a[i].date, newest) > 0) cpy(newest, sizeof newest, fl.a[i].date);
    fmt(t, sizeof t, "\",\"auditReadable\":%s,\"auditFiles\":%d,\"newest\":\"%s\"", readable ? "true" : "false", fl.n, newest); b_str(b, t); free(fl.a);
    b_str(b, ",\"share\":{\"set\":"); b_str(b, share && share[0] ? "true" : "false");
    if (share && share[0]) {                                                                                  /* can this user read and write there? */
        int canlist = path_ok(share) && plat_list_dir(share, fl_add, &(FList){0}), canwrite = 0;
        if (path_ok(share)) { char tp[1300], nm[80]; fmt(nm, sizeof nm, "erp-write-test-%s.tmp", g_pc); join(tp, sizeof tp, share, nm); canwrite = plat_append(tp, "x", 1); plat_remove(tp); }
        fmt(t, sizeof t, ",\"valid\":%s,\"readable\":%s,\"writable\":%s", path_ok(share) ? "true" : "false", canlist ? "true" : "false", canwrite ? "true" : "false"); b_str(b, t);
    }
    b_str(b, "}}");
}
void col_audit_json(const char *share, const char *from, const char *to, const char *cfrom, Buf *b) {
    col_init(); FList loc = {0}, rem = {0}; int lok = plat_list_dir(g_audit, fl_add, &loc), sset = share && share[0] && path_ok(share), sok = sset && plat_list_dir(share, fl_add, &rem);
    size_t total = 0; int skipped = 0, trunc = 0, first = 1; char t[200];
    fmt(t, sizeof t, "{\"local\":{\"ok\":%s,\"n\":%d},\"share\":{\"set\":%s,\"ok\":%s,\"n\":%d},\"files\":[", lok ? "true" : "false", loc.n, sset ? "true" : "false", sok ? "true" : "false", rem.n); b_str(b, t);
    for (int pass = 0; pass < 2; pass++) {
        FList *l = pass == 0 ? &loc : &rem; const char *dir = pass == 0 ? g_audit : share;
        for (int i = 0; i < l->n; i++) {
            const FEnt *e = &l->a[i]; const char *lo = e->kind == 1 ? from : cfrom;
            if (strcmp(e->date, lo) < 0 || strcmp(e->date, to) > 0) continue;
            if (pass == 1) { int k = fl_find(&loc, e->name); if (k >= 0 && loc.a[k].mtime >= e->mtime) continue; }          /* same file on both sides: the newer one counts once */
            else if (sok) { int k = fl_find(&rem, e->name); if (k >= 0 && rem.a[k].mtime > e->mtime) continue; }
            if (e->size > 400000) { skipped++; continue; }
            if (total > 24u * 1024 * 1024) { trunc = 1; continue; }
            char p[1300]; size_t n = 0; join(p, sizeof p, dir, e->name); char *d = plat_read_tail(p, 400000, &n); if (!d) { skipped++; continue; }
            if (!first) b_str(b, ",");
            first = 0; total += n;
            b_str(b, "{\"name\":\""); b_json(b, e->name, strlen(e->name)); b_str(b, "\",\"src\":\""); b_str(b, pass ? "share" : "local"); b_str(b, "\",\"text\":\""); b_json(b, d, n); b_str(b, "\"}"); free(d);
        }
    }
    fmt(t, sizeof t, "],\"skipped\":%d,\"truncated\":%s}", skipped, trunc ? "true" : "false"); b_str(b, t); free(loc.a); free(rem.a);
}
