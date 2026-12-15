#ifndef ERP_PLAT_H
#define ERP_PLAT_H
#include <stddef.h>
#include <stdint.h>
/* Thin platform layer. Everything is UTF-8 on this side. erp.c is portable C;
   plat_win.c is the real Windows build, plat_posix.c exists so the server logic
   can be tested on a build machine against a fake engine. */
typedef uintptr_t sock_t;
#define SOCK_BAD ((sock_t)~(uintptr_t)0)

int    plat_net_init(void);
sock_t plat_listen_local(int *port);          /* 127.0.0.1, port 0 = any; returns the bound port in *port */
sock_t plat_accept(sock_t listener);
int    plat_recv(sock_t s, void *buf, int n); /* <=0 on close/timeout/error */
int    plat_send(sock_t s, const void *buf, int n);
void   plat_close(sock_t s);
void   plat_recv_timeout(sock_t s, int ms);

/* UDP, IPv4 only (used for the SNMP range scan). Addresses are host-order integers: 10.10.1.5 = 0x0A0A0105. */
sock_t plat_udp_open(void);                                                   /* unbound socket; SOCK_BAD on failure */
int    plat_udp_send(sock_t s, uint32_t ip, int port, const void *buf, int n);   /* 1 = sent */
int    plat_udp_recv(sock_t s, void *buf, int n, uint32_t *from_ip, int timeout_ms);   /* >0 bytes, 0 = timeout, <0 = error */

int    plat_thread(void (*fn)(void *), void *arg);
void   plat_lock(int which);                  /* 0 = state lock, 1 = printer-operation lock */
void   plat_unlock(int which);
void   plat_sleep(int ms);
long long plat_ms(void);
void   plat_now(char *buf, size_t cap);       /* "YYYY-MM-DD HH:MM:SS" local time */
int    plat_random(void *buf, size_t n);      /* cryptographic */

const char *plat_exe_path(void);              /* full path of the running program */
const char *plat_exe_dir(void);               /* folder of the running program, no trailing slash */
int    plat_mkdir(const char *path);
int    plat_exists(const char *path);
int    plat_append(const char *path, const void *data, size_t n);
int    plat_write(const char *path, const void *data, size_t n);   /* temp file, then replace */
long long plat_size(const char *path);        /* -1 if missing */
char  *plat_read_tail(const char *path, size_t max, size_t *n);    /* last <=max bytes, malloc'd, NUL-terminated */
int    plat_remove(const char *path);
int    plat_rename_over(const char *from, const char *to);

/* Runs a program without a window; stdout+stderr captured (capped at 8 MB). Returns 1 if it ran. */
int    plat_run(const char *exe, const char *const *argv, int argc, const char *cwd,
                char **out, size_t *outlen, int *exitcode, int timeout_ms);
/* Collector support (headless modes, audit files, time). */
int       plat_tcp_probe(uint32_t ip, int port, int timeout_ms);                 /* 1 = a TCP connection was accepted */
long long plat_epoch(void);                                                      /* UTC seconds since 1970 */
void      plat_local_from_epoch(long long e, int *y, int *mo, int *d, int *h, int *mi, int *s);   /* local clock for that moment (zone + daylight saving) */
typedef void (*plat_list_fn)(const char *name, long long size, long long mtime_epoch, void *ctx);
int       plat_list_dir(const char *dir, plat_list_fn fn, void *ctx);            /* regular files only; 1 if the folder could be read */
int       plat_argc(void);
const char *plat_arg(int i);                                                     /* UTF-8; arg 0 is the program */
int       plat_run_elevated(const char *exe, const char *const *argv, int argc, int *exitcode, int timeout_ms);   /* Windows: UAC prompt. 1 = ran to the end */

const char *plat_fallback_dir(void);          /* per-user writable folder, used if the program folder is read-only */
int    plat_getenv(const char *name, char *buf, size_t cap);   /* 1 if set */
int    plat_open_ui(const char *url, const char *profile_dir);   /* 1 = app-style window started */
int    plat_single_instance(void);            /* 1 = we are the only copy */
unsigned plat_pid(void);
int    plat_launch_background(const char *exe, const char *const *argv, int argc, const char *cwd);
int    plat_github_token_save(const char *token); /* empty deletes; Windows Credential Manager */
int    plat_github_token_present(void);
void   plat_fatal(const char *msg);
#endif
