/* Unit tests for the pure parts of native/collect.c. Linked with plat_posix.c, so this file provides erp_main(). */
#include "../native/collect.h"
#include "../native/plat.h"
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
static int runs, fails;
#define CHECK(name, cond) do { runs++; if (!(cond)) { fails++; printf("FAIL: %s\n", name); } } while (0)

typedef struct { int n; ColJob j[8]; } Got;
static void cb(const ColJob *j, void *ctx) { Got *g = ctx; if (g->n < 8) g->j[g->n] = *j; g->n++; }

#define EV(id, time, p2, p3, p5, p6, p8) \
 "<Event xmlns='http://schemas.microsoft.com/win/2004/08/events/event'><System><Provider Name='Microsoft-Windows-PrintService'/><EventID" id "<TimeCreated SystemTime='" time "'/><EventRecordID>9</EventRecordID></System>" \
 "<UserData><DocumentPrinted xmlns='http://manifests.microsoft.com/win/2005/08/windows/printing/spooler/core/events'><Param1>15</Param1><Param2>" p2 "</Param2><Param3>" p3 "</Param3><Param4>\\\\PC1</Param4><Param5>" p5 "</Param5><Param6>" p6 "</Param6><Param7>123456</Param7><Param8>" p8 "</Param8></DocumentPrinted></UserData></Event>\r\n"

static int contains_secret(const ColJob *j) { return strstr(j->user, "TOPSECRET") || strstr(j->queue, "TOPSECRET") || strstr(j->port, "TOPSECRET"); }

int erp_main(void) {
    /* ---- time: reference values computed independently in Python (calendar.timegm) ---- */
    CHECK("iso -> epoch", col_iso_to_epoch("2026-11-27T04:05:06.1234567Z") == 1795752306LL);
    CHECK("epoch 0", col_iso_to_epoch("1970-01-01T00:00:00.000Z") == 0);
    CHECK("year 2038 (past 32-bit)", col_iso_to_epoch("2038-01-19T03:14:08Z") == 2147483648LL);
    CHECK("malformed iso refused", col_iso_to_epoch("2026-13-27T04:05:06Z") < 0 && col_iso_to_epoch("garbage") < 0 && col_iso_to_epoch("2026-11-27") < 0 && col_iso_to_epoch("") < 0 && col_iso_to_epoch("2026-11-27T25:00:00Z") < 0);
    { char o[40]; col_epoch_to_iso(1795752306LL, o, sizeof o); CHECK("epoch -> iso", !strcmp(o, "2026-11-27T04:05:06.000Z"));
      int ok = 1; for (long long e = 0; e < 4000000000LL; e += 86399 * 311 + 17) { col_epoch_to_iso(e, o, sizeof o); if (col_iso_to_epoch(o) != e) ok = 0; } CHECK("round trip across 1970..2096", ok); }
    setenv("TZ", "PHT-8", 1); tzset();                                                                  /* Philippines: UTC+8, no daylight saving */
    { char d[16]; col_local_date(1795712400LL, d, sizeof d); CHECK("17:00Z is already tomorrow in UTC+8", !strcmp(d, "2026-11-27"));
      col_local_date(1795708799LL, d, sizeof d); CHECK("15:59:59Z is still today in UTC+8", !strcmp(d, "2026-11-26")); }
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1); tzset();                                             /* daylight saving starts 2026-03-29 01:00Z */
    { int y, mo, d, h, mi, s; plat_local_from_epoch(1774744200LL, &y, &mo, &d, &h, &mi, &s); CHECK("00:30Z = 01:30 winter time", h == 1 && d == 29);
      plat_local_from_epoch(1774747800LL, &y, &mo, &d, &h, &mi, &s); CHECK("01:30Z = 03:30 summer time (clock jumped)", h == 3 && d == 29); }
    setenv("TZ", "PHT-8", 1); tzset();

    /* ---- print events ---- */
    static const char xml[] =
        EV(">307</EventID>", "2026-11-26T17:00:00.1234567Z", "TOPSECRET-budget-2026.xlsx", "maria", "Front Desk L5290", "IP_10.10.1.5", "3")
        EV(" Qualifiers='0'>307</EventID>", "2026-11-26T18:30:00.000Z", "TOPSECRET payroll &amp; salaries.pdf", "j&amp;j", "Back &lt;Office&gt; XP-801", "USB001", "12")
        EV(">800</EventID>", "2026-11-26T18:31:00.000Z", "TOPSECRET-not-a-print-event", "nobody", "Nowhere", "x", "99")
        EV(">307</EventID>", "2026-11-26T19:00:00.000Z", "TOPSECRET\r\nmultiline", "bad\nuser", "Q\tTab", "P", "not-a-number")
        EV(">307</EventID>", "garbage-time", "TOPSECRET", "x", "y", "z", "1");
    Got g; memset(&g, 0, sizeof g); int n = col_parse_events(xml, sizeof xml - 1, cb, &g);
    CHECK("three print events found (non-print and bad-time events skipped)", n == 3 && g.n == 3);
    CHECK("event 1 fields", g.j[0].t == 1795712400LL && !strcmp(g.j[0].user, "maria") && !strcmp(g.j[0].queue, "Front Desk L5290") && !strcmp(g.j[0].port, "IP_10.10.1.5") && g.j[0].pages == 3);
    CHECK("Qualifiers attribute and XML entities handled", !strcmp(g.j[1].user, "j&j") && !strcmp(g.j[1].queue, "Back <Office> XP-801") && g.j[1].pages == 12);
    CHECK("control characters become spaces, bad page count is 0", !strcmp(g.j[2].user, "bad user") && !strcmp(g.j[2].queue, "Q Tab") && g.j[2].pages == 0);
    CHECK("PRIVACY: the document name never appears in any parsed field", !contains_secret(&g.j[0]) && !contains_secret(&g.j[1]) && !contains_secret(&g.j[2]));
    { int any = 0; for (int i = 0; i < 3; i++) { const unsigned char *b = (const unsigned char *)&g.j[i]; for (size_t k = 0; k + 9 <= sizeof g.j[i]; k++) if (!memcmp(b + k, "TOPSECRET", 9)) any = 1; } CHECK("PRIVACY: not even in the unused bytes of the structure", !any); }
    { Got g2; memset(&g2, 0, sizeof g2); CHECK("empty / no events", col_parse_events("", 0, cb, &g2) == 0 && col_parse_events("<Events/>", 9, cb, &g2) == 0 && g2.n == 0); }
    /* every truncation of the real data and random garbage must survive (run under ASan) */
    { Got g3; int bad = 0; size_t L = sizeof xml - 1; for (size_t k = 0; k < L; k += 7) { char *c = malloc(k ? k : 1); memcpy(c, xml, k); memset(&g3, 0, sizeof g3); col_parse_events(c, k, cb, &g3); free(c); (void)bad; } CHECK("every 7th truncation survived", 1);
      srand(7); for (int i = 0; i < 3000; i++) { char r[300]; size_t k = (size_t)(rand() % 300); for (size_t j = 0; j < k; j++) r[j] = "<>/ EventIDParam3'\"&#x;0123"[rand() % 28]; memset(&g3, 0, sizeof g3); col_parse_events(r, k, cb, &g3); } CHECK("3000 random tag-soup inputs survived", 1); }
    { char big[300000]; memset(big, 'A', sizeof big); memcpy(big, "<Event ><EventID>307</EventID><TimeCreated SystemTime='2026-11-26T17:00:00Z'/><Param3>", 82); Got g4; memset(&g4, 0, sizeof g4);
      col_parse_events(big, sizeof big, cb, &g4); CHECK("huge unterminated field does not overflow", 1); }

    /* ---- collector settings ---- */
    ColConf c; char err[200];
    CHECK("valid settings", col_conf_parse("community=print26\nshare=/srv/prints\nprinter=10.10.1.5\nprinter=172.40.1.9\nprinter=10.10.1.5\ndays=5\nnotice=2026-11-27\n", &c, err, sizeof err)
          && c.nprinters == 2 && c.days == 5 && !strcmp(c.community, "print26") && !strcmp(c.share, "/srv/prints") && !strcmp(c.notice, "2026-11-27"));
    CHECK("defaults", col_conf_parse("", &c, err, sizeof err) && !strcmp(c.community, "public") && c.days == 3 && c.nprinters == 0 && !c.notice[0]);
    { const char *bad[] = {"community=has space", "community=", "share=relative/path", "share=/a/../b", "share=/a|b", "printer=300.1.1.1", "printer=127.0.0.1", "printer=224.0.0.5", "printer=0.0.0.1",
                           "days=0", "days=32", "notice=abc", "unknown=1", "novalue", "printer=10.0.0.1x"};
      for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) { char t[80]; snprintf(t, sizeof t, "rejects '%s'", bad[i]); CHECK(t, !col_conf_parse(bad[i], &c, err, sizeof err)); } }
    { char many[COL_MAX_PRINTERS * 20 + 400]; many[0] = 0; for (int i = 0; i < COL_MAX_PRINTERS + 1; i++) { char l[40]; snprintf(l, sizeof l, "printer=10.%d.%d.5\n", i / 250, i % 250); strcat(many, l); }
      CHECK("more than 256 printers refused", !col_conf_parse(many, &c, err, sizeof err) && strstr(err, "256")); }
    col_allow_loop = 1; CHECK("loopback only with the test hook", col_conf_parse("printer=127.0.0.5", &c, err, sizeof err)); col_allow_loop = 0;
    { Buf b = {0}; ColConf d; col_conf_parse("community=x1\nprinter=10.1.1.1\nnotice=2026-11-27\nshare=/a/b\n", &d, err, sizeof err); col_conf_text(&d, &b);
      ColConf e; CHECK("settings text round-trips", b.p && col_conf_parse(b.p, &e, err, sizeof err) && e.nprinters == 1 && !strcmp(e.share, "/a/b") && !strcmp(e.community, "x1")); free(b.p); }
    CHECK("path_ok", path_ok("/srv/x") && !path_ok("srv/x") && !path_ok("/") && !path_ok("/a/../b") && path_ok("/a/..b/c") && !path_ok("/a/b/..") && !path_ok("/a\"b"));

    printf("%d collector checks, %d failed\n", runs, fails);
    exit(fails ? 1 : 0);
}
