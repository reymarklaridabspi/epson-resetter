#ifndef APP_WINDOWS
/* Test/build-machine platform layer: lets the server be exercised on Linux against a fake engine. */
#define _GNU_SOURCE
#include "plat.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <dirent.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern int erp_main(void);
static int g_argc; static char **g_argv;
static pthread_mutex_t mu[2] = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER};
int plat_net_init(void) { signal(SIGPIPE, SIG_IGN); return 1; }
sock_t plat_listen_local(int *port) {
    int s = socket(AF_INET, SOCK_STREAM, 0); if (s < 0) return SOCK_BAD;
    int one = 1; setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {0}; a.sin_family = AF_INET; a.sin_port = htons((unsigned short)*port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, (void *)&a, sizeof a) || listen(s, 32)) { close(s); return SOCK_BAD; }
    socklen_t n = sizeof a; getsockname(s, (void *)&a, &n); *port = ntohs(a.sin_port); return (sock_t)s;
}
sock_t plat_accept(sock_t l) { int c = accept((int)l, NULL, NULL); return c < 0 ? SOCK_BAD : (sock_t)c; }
int plat_recv(sock_t s, void *b, int n) { return (int)recv((int)s, b, (size_t)n, 0); }
int plat_send(sock_t s, const void *b, int n) { return (int)send((int)s, b, (size_t)n, MSG_NOSIGNAL); }
void plat_close(sock_t s) { close((int)s); }
void plat_recv_timeout(sock_t s, int ms) { struct timeval t = {ms / 1000, (ms % 1000) * 1000}; setsockopt((int)s, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t); }
sock_t plat_udp_open(void) { int s = socket(AF_INET, SOCK_DGRAM, 0); return s < 0 ? SOCK_BAD : (sock_t)s; }
int plat_udp_send(sock_t s, uint32_t ip, int port, const void *b, int n) {
    struct sockaddr_in a = {0}; a.sin_family = AF_INET; a.sin_port = htons((unsigned short)port); a.sin_addr.s_addr = htonl(ip);
    return sendto((int)s, b, (size_t)n, 0, (void *)&a, sizeof a) == n;
}
int plat_udp_recv(sock_t s, void *b, int n, uint32_t *from, int ms) {
    struct pollfd p = {(int)s, POLLIN, 0}; int r = poll(&p, 1, ms); if (r == 0) return 0; if (r < 0) return -1;
    struct sockaddr_in a; socklen_t al = sizeof a; ssize_t k = recvfrom((int)s, b, (size_t)n, 0, (void *)&a, &al);
    if (k < 0) return -1;
    *from = ntohl(a.sin_addr.s_addr); return (int)k;
}
typedef struct { void (*fn)(void *); void *arg; } Tc;
static void *tramp(void *p) { Tc c = *(Tc *)p; free(p); c.fn(c.arg); return NULL; }
int plat_thread(void (*fn)(void *), void *arg) {
    Tc *c = malloc(sizeof *c); if (!c) return 0; c->fn = fn; c->arg = arg;
    pthread_t t; if (pthread_create(&t, NULL, tramp, c)) { free(c); return 0; } pthread_detach(t); return 1;
}
void plat_lock(int w) { pthread_mutex_lock(&mu[w]); }
void plat_unlock(int w) { pthread_mutex_unlock(&mu[w]); }
void plat_sleep(int ms) { usleep((useconds_t)ms * 1000); }
long long plat_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
void plat_now(char *b, size_t c) { time_t t = time(NULL); struct tm m; localtime_r(&t, &m); strftime(b, c, "%Y-%m-%d %H:%M:%S", &m); }
int plat_random(void *b, size_t n) { FILE *f = fopen("/dev/urandom", "rb"); if (!f) return 0; size_t k = fread(b, 1, n, f); fclose(f); return k == n; }
const char *plat_exe_path(void) { static char d[1024]; ssize_t n = readlink("/proc/self/exe", d, sizeof d - 1); if (n < 0) return ""; d[n] = 0; return d; }
const char *plat_exe_dir(void) { static char d[1024]; ssize_t n = readlink("/proc/self/exe", d, sizeof d - 1); if (n < 0) return "."; d[n] = 0; char *s = strrchr(d, '/'); if (s) *s = 0; return d; }
int plat_mkdir(const char *p) { return mkdir(p, 0755) == 0 || errno == EEXIST; }
int plat_exists(const char *p) { struct stat st; return stat(p, &st) == 0; }
int plat_append(const char *p, const void *d, size_t n) {
    int f = open(p, O_WRONLY | O_CREAT | O_APPEND, 0644); if (f < 0) return 0;
    ssize_t k = write(f, d, n); close(f); return k == (ssize_t)n;
}
int plat_write(const char *p, const void *d, size_t n) {
    char t[1300]; snprintf(t, sizeof t, "%s.tmp", p); int f = open(t, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (f < 0) return 0;
    ssize_t k = write(f, d, n); fsync(f); close(f); if (k != (ssize_t)n) return 0; return rename(t, p) == 0;
}
long long plat_size(const char *p) { struct stat st; return stat(p, &st) ? -1 : (long long)st.st_size; }
char *plat_read_tail(const char *p, size_t max, size_t *n) {
    int f = open(p, O_RDONLY); if (f < 0) return NULL; struct stat st; fstat(f, &st);
    size_t sz = (size_t)st.st_size, take = sz > max ? max : sz; char *b = malloc(take + 1); if (!b) { close(f); return NULL; }
    size_t got = 0; while (got < take) { ssize_t k = pread(f, b + got, take - got, (off_t)(sz - take + got)); if (k <= 0) break; got += (size_t)k; }
    close(f); b[got] = 0; *n = got; return b;
}
int plat_remove(const char *p) { return unlink(p) == 0; }
int plat_rename_over(const char *a, const char *b) { return rename(a, b) == 0; }
int plat_run(const char *exe, const char *const *argv, int argc, const char *cwd, char **out, size_t *outlen, int *code, int timeout_ms) {
    int pf[2]; if (pipe(pf)) return 0;
    char **av = calloc((size_t)argc + 2, sizeof *av); av[0] = (char *)exe; for (int i = 0; i < argc; i++) av[i + 1] = (char *)argv[i];
    pid_t pid = fork(); if (pid < 0) { free(av); return 0; }
    if (!pid) { dup2(pf[1], 1); dup2(pf[1], 2); close(pf[0]); close(pf[1]); int nul = open("/dev/null", O_RDONLY); dup2(nul, 0); if (cwd && chdir(cwd)) _exit(127); execv(exe, av); _exit(127); }
    close(pf[1]); free(av);
    size_t used = 0, cap = 4096; char *b = malloc(cap); long long t0 = plat_ms(); int killed = 0;
    for (;;) {
        struct pollfd p = {pf[0], POLLIN, 0}; int r = poll(&p, 1, 100);
        if (r > 0) { if (used + 4097 > cap) { cap *= 2; b = realloc(b, cap); } ssize_t k = read(pf[0], b + used, 4096); if (k <= 0) break; used += (size_t)k; if (used > 8u << 20) used = 8u << 20; }
        if (plat_ms() - t0 > timeout_ms) { kill(pid, SIGKILL); killed = 1; break; }
    }
    close(pf[0]); int st = 0; waitpid(pid, &st, 0); b[used] = 0; *out = b; *outlen = used;
    *code = killed ? -2 : WIFEXITED(st) ? WEXITSTATUS(st) : -1; return 1;
}
const char *plat_fallback_dir(void) { const char *h = getenv("HOME"); return h ? h : "/tmp"; }
int plat_getenv(const char *n, char *b, size_t c) { const char *v = getenv(n); if (!v) return 0; snprintf(b, c, "%s", v); return 1; }
int plat_open_ui(const char *url, const char *prof) { (void)prof; fprintf(stderr, "UI: %s\n", url); return 0; }
int plat_single_instance(void) { int f = open("/tmp/erp-test.lock", O_CREAT | O_RDWR, 0644); return f >= 0 && flock(f, LOCK_EX | LOCK_NB) == 0; }
void plat_fatal(const char *m) { fprintf(stderr, "FATAL: %s\n", m); }
int plat_tcp_probe(uint32_t ip, int port, int ms) {
    int s = socket(AF_INET, SOCK_STREAM, 0); if (s < 0) return 0;
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
    struct sockaddr_in a = {0}; a.sin_family = AF_INET; a.sin_port = htons((unsigned short)port); a.sin_addr.s_addr = htonl(ip);
    int ok = 0, r = connect(s, (void *)&a, sizeof a);
    if (r == 0) ok = 1;
    else if (errno == EINPROGRESS) {
        struct pollfd p = {s, POLLOUT, 0};
        if (poll(&p, 1, ms) > 0) { int e = 1; socklen_t l = sizeof e; getsockopt(s, SOL_SOCKET, SO_ERROR, &e, &l); ok = e == 0; }
    }
    close(s); return ok;
}
long long plat_epoch(void) { return (long long)time(NULL); }
void plat_local_from_epoch(long long e, int *y, int *mo, int *d, int *h, int *mi, int *s) {
    time_t t = (time_t)e; struct tm m; localtime_r(&t, &m);
    *y = m.tm_year + 1900; *mo = m.tm_mon + 1; *d = m.tm_mday; *h = m.tm_hour; *mi = m.tm_min; *s = m.tm_sec;
}
int plat_list_dir(const char *dir, plat_list_fn fn, void *ctx) {
    DIR *dp = opendir(dir); if (!dp) return 0;
    struct dirent *e;
    while ((e = readdir(dp))) {
        char p[1400]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name); struct stat st;
        if (stat(p, &st) == 0 && S_ISREG(st.st_mode)) fn(e->d_name, (long long)st.st_size, (long long)st.st_mtime, ctx);
    }
    closedir(dp); return 1;
}
int plat_argc(void) { return g_argc; }
const char *plat_arg(int i) { return i >= 0 && i < g_argc ? g_argv[i] : ""; }
int plat_run_elevated(const char *exe, const char *const *argv, int argc, int *code, int ms) {     /* the test build has no UAC: just run it */
    char *out = NULL; size_t n = 0; int ok = plat_run(exe, argv, argc, NULL, &out, &n, code, ms); free(out); return ok;
}
int main(int argc, char **argv) { g_argc = argc; g_argv = argv; return erp_main(); }
unsigned plat_pid(void) { return (unsigned)getpid(); }
int plat_launch_background(const char *exe, const char *const *argv, int argc, const char *cwd) { (void)exe; (void)argv; (void)argc; (void)cwd; return 0; }
int plat_github_token_save(const char *token) { (void)token; return 0; }
int plat_github_token_present(void) { return 0; }
#endif
