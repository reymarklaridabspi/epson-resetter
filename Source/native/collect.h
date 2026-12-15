#ifndef ERP_COLLECT_H
#define ERP_COLLECT_H
/* Print-audit data collection: reads the Windows print log (event 307) and printers' page counters, writes small
   daily CSV files, and installs/removes the scheduled tasks. Runs headless (--collect, --setup-collector) and also
   serves the local server (checks, audit file listing, publishing to a shared folder). */
#include "snmp.h"
#include "util.h"

#define COL_TASK_DAILY "EpsonResetterPro Print Collector"
#define COL_TASK_START "EpsonResetterPro Print Collector (startup)"
#define COL_LOG "Microsoft-Windows-PrintService/Operational"
#define COL_LOG_BYTES 52428800
#define COL_OID_SYSDESCR "1.3.6.1.2.1.1.1.0"
#define COL_OID_MODEL "1.3.6.1.2.1.25.3.2.1.3.1"          /* hrDeviceDescr.1 */
#define COL_OID_SERIAL "1.3.6.1.2.1.43.5.1.1.17.1"        /* prtGeneralSerialNumber.1 */
#define COL_OID_PAGES "1.3.6.1.2.1.43.10.2.1.4.1.1"       /* prtMarkerLifeCount.1.1: the printer's own lifetime page counter */
#define COL_MAX_PRINTERS 256

extern int col_snmp_port, col_allow_loop;     /* 161 / 0; changed only by the ERP_SNMP_PORT / ERP_SNMP_TEST test hooks */

/* ---- time ---- */
long long col_iso_to_epoch(const char *s);                           /* "2026-11-27T04:05:06.1234567Z" -> UTC seconds, -1 if malformed */
void col_epoch_to_iso(long long e, char *o, size_t cap);             /* "2026-11-27T04:05:06.000Z" */
void col_local_date(long long e, char *o, size_t cap);               /* local calendar date "YYYY-MM-DD" */

/* ---- print log events. Only user, printer (queue), port, page count and time are ever read. The document name is never touched. ---- */
typedef struct { long long t; char user[96], queue[160], port[96]; long pages; } ColJob;
typedef void (*ColJobFn)(const ColJob *j, void *ctx);
int col_parse_events(const char *xml, size_t n, ColJobFn fn, void *ctx);      /* returns the number of print events found */

/* ---- SNMP: ask several printers several questions at once (two attempts) ---- */
int col_snmp_query(const uint32_t *ips, int nip, const char *community, const char *const *oids, int noid, SnmpVal *out, unsigned char *got);

/* ---- configuration (collector.conf, written by the elevated setup) ---- */
typedef struct { char community[40], share[250], notice[16]; uint32_t printers[COL_MAX_PRINTERS]; int nprinters, days; } ColConf;
int  col_conf_parse(const char *text, ColConf *c, char *err, size_t ecap);
void col_conf_text(const ColConf *c, Buf *b);

/* ---- entry points ---- */
int  col_main(void);                                   /* handles --collect / --setup-collector / --remove-collector; -1 if this is a normal start */
int  col_elevated(const char *mode, const char *arg, int *exitcode);   /* relaunch this program with UAC and wait */
void col_pc_check_json(const char *share, Buf *b);
void col_audit_json(const char *share, const char *from, const char *to, const char *cfrom, Buf *b);
int  col_publish(const char *share, int *copied, int *failed, char *err, size_t ecap);
const char *col_base_dir(void);
#endif
