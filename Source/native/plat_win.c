#ifdef APP_WINDOWS
#include "plat.h"
#include "winapi.h"
#include <stdlib.h>
#include <string.h>

extern int erp_main(void);
static H g_mu[2];

/* ---- UTF-8 <-> UTF-16 ---- */
static wchar_t *w(const char *s) {
    int n = MultiByteToWideChar(65001, 0, s, -1, NULL, 0); if (n <= 0) return NULL;
    wchar_t *o = malloc((size_t)n * sizeof *o); if (!o) return NULL;
    MultiByteToWideChar(65001, 0, s, -1, o, n); return o;
}
static void u8(const wchar_t *s, char *out, size_t cap) {
    if (!WideCharToMultiByte(65001, 0, s, -1, out, (int)cap, NULL, NULL)) out[0] = 0;
}

static size_t wlen(const wchar_t *s) { size_t n = 0; while (s[n]) n++; return n; }

/* ---- sockets ---- */
int plat_net_init(void) {
    /* Initialize both locks before HTTP workers exist. Lazy initialization in
     * two simultaneous first requests can otherwise create different mutexes. */
    for (int i = 0; i < 2; i++) {
        if (!g_mu[i]) g_mu[i] = CreateMutexW(NULL, 0, NULL);
        if (!g_mu[i]) return 0;
    }
    unsigned char d[512]; return WSAStartup(0x0202, d) == 0;
}
sock_t plat_listen_local(int *port) {
    uintptr_t s = socket(2, 1, 6); if (s == SOCK_BAD) return SOCK_BAD;
    SockAddr a; memset(&a, 0, sizeof a); a.family = 2; a.port = htons((uint16_t)*port);
    ((unsigned char *)&a.addr)[0] = 127; ((unsigned char *)&a.addr)[3] = 1;          /* 127.0.0.1 only */
    if (bind(s, &a, sizeof a) || listen(s, 32)) { closesocket(s); return SOCK_BAD; }
    int len = (int)sizeof a; if (getsockname(s, &a, &len)) { closesocket(s); return SOCK_BAD; }
    *port = ntohs(a.port); return s;
}
sock_t plat_accept(sock_t l) { return accept(l, NULL, NULL); }
int plat_recv(sock_t s, void *b, int n) { return recv(s, b, n, 0); }
int plat_send(sock_t s, const void *b, int n) { return send(s, b, n, 0); }
void plat_close(sock_t s) { closesocket(s); }
void plat_recv_timeout(sock_t s, int ms) { D v = (D)ms; setsockopt(s, 0xffff, 0x1006, &v, 4); }

/* UDP. SIO_UDP_CONNRESET is switched off: otherwise an ICMP "port unreachable" from any dead address in the
   range makes the next recvfrom fail with WSAECONNRESET and the scan would lose replies from real printers. */
sock_t plat_udp_open(void) {
    uintptr_t s = socket(2, 2, 17); if (s == SOCK_BAD) return SOCK_BAD;
    D off = 0, got = 0, big = 262144; WSAIoctl(s, 0x9800000Cu, &off, 4, NULL, 0, &got, NULL, NULL);
    setsockopt(s, 0xffff, 0x1002, &big, 4);                                          /* SO_RCVBUF */
    return s;
}
int plat_udp_send(sock_t s, uint32_t ip, int port, const void *b, int n) {
    SockAddr a; memset(&a, 0, sizeof a); a.family = 2; a.port = htons((uint16_t)port);
    ((unsigned char *)&a.addr)[0] = (unsigned char)(ip >> 24); ((unsigned char *)&a.addr)[1] = (unsigned char)(ip >> 16);
    ((unsigned char *)&a.addr)[2] = (unsigned char)(ip >> 8); ((unsigned char *)&a.addr)[3] = (unsigned char)ip;
    return sendto(s, b, n, 0, &a, (int)sizeof a) == n;
}
int plat_udp_recv(sock_t s, void *b, int n, uint32_t *from, int ms) {
    D v = (D)(ms < 1 ? 1 : ms); setsockopt(s, 0xffff, 0x1006, &v, 4);
    SockAddr a; int al = (int)sizeof a; int k = recvfrom(s, b, n, 0, &a, &al);
    if (k < 0) return WSAGetLastError() == 10060 ? 0 : -1;                           /* WSAETIMEDOUT = quiet, not an error */
    { const unsigned char *x = (const unsigned char *)&a.addr; *from = (uint32_t)x[0] << 24 | (uint32_t)x[1] << 16 | (uint32_t)x[2] << 8 | x[3]; }
    return k;
}

/* ---- threads, locks, time ---- */
typedef struct { void (*fn)(void *); void *arg; } Tc;
static D tramp(void *p) { Tc c = *(Tc *)p; free(p); c.fn(c.arg); return 0; }
int plat_thread(void (*fn)(void *), void *arg) {
    Tc *c = malloc(sizeof *c); if (!c) return 0; c->fn = fn; c->arg = arg;
    H t = CreateThread(NULL, 0, tramp, c, 0, NULL); if (!t) { free(c); return 0; } CloseHandle(t); return 1;
}
void plat_lock(int i) { if (!g_mu[i]) g_mu[i] = CreateMutexW(NULL, 0, NULL); WaitForSingleObject(g_mu[i], 0xffffffffu); }
void plat_unlock(int i) { ReleaseMutex(g_mu[i]); }
void plat_sleep(int ms) { Sleep((D)ms); }
long long plat_ms(void) { return (long long)GetTickCount64(); }
static void two(char *p, unsigned v) { p[0] = (char)('0' + v / 10 % 10); p[1] = (char)('0' + v % 10); }
void plat_now(char *b, size_t cap) {
    uint16_t t[8]; GetLocalTime(t); if (cap < 20) { if (cap) b[0] = 0; return; }
    two(b, t[0] / 100); two(b + 2, t[0] % 100); b[4] = '-'; two(b + 5, t[1]); b[7] = '-'; two(b + 8, t[3]);
    b[10] = ' '; two(b + 11, t[4]); b[13] = ':'; two(b + 14, t[5]); b[16] = ':'; two(b + 17, t[6]); b[19] = 0;
}
int plat_random(void *b, size_t n) { return BCryptGenRandom(NULL, b, (D)n, 2) >= 0; }

/* ---- files ---- */
const char *plat_exe_path(void) { static char out[3000]; wchar_t p[1500]; D n = GetModuleFileNameW(NULL, p, 1500); if (!n || n >= 1500) return ""; u8(p, out, sizeof out); return out; }
const char *plat_exe_dir(void) {
    static char out[3000]; wchar_t p[1500]; D n = GetModuleFileNameW(NULL, p, 1500);
    if (!n || n >= 1500) {
        return ".";
    }
    wchar_t *s = p + n;
    while (s > p && *s != L'\\') {
        s--;
    }
    *s = 0;
    u8(p, out, sizeof out);
    return out;
}
int plat_mkdir(const char *path) { wchar_t *p = w(path); if (!p) return 0; B ok = CreateDirectoryW(p, NULL); D e = GetLastError(); free(p); return ok || e == 183; }
int plat_exists(const char *path) { wchar_t *p = w(path); if (!p) return 0; D a = GetFileAttributesW(p); free(p); return a != 0xffffffffu; }
int plat_append(const char *path, const void *d, size_t n) {
    wchar_t *p = w(path); if (!p) return 0;
    H f = CreateFileW(p, 4, 3, NULL, 4, 0x80, NULL); free(p); if (f == BAD_HANDLE) return 0;
    D k = 0; B ok = WriteFile(f, d, (D)n, &k, NULL); CloseHandle(f); return ok && k == (D)n;
}
int plat_write(const char *path, const void *d, size_t n) {
    wchar_t *p = w(path); if (!p) return 0; size_t L = wlen(p);
    wchar_t *t = malloc((L + 5) * sizeof *t); if (!t) { free(p); return 0; }
    memcpy(t, p, L * sizeof *t); t[L] = L'.'; t[L + 1] = L't'; t[L + 2] = L'm'; t[L + 3] = L'p'; t[L + 4] = 0;
    H f = CreateFileW(t, 0x40000000u, 0, NULL, 2, 0x80, NULL); int ok = 0;
    if (f != BAD_HANDLE) {
        D k = 0; ok = WriteFile(f, d, (D)n, &k, NULL) && k == (D)n;
        if (ok) ok = FlushFileBuffers(f);
        CloseHandle(f);
        if (ok) ok = MoveFileExW(t, p, 1 | 8);
        if (!ok) DeleteFileW(t);
    }
    free(t); free(p); return ok;
}
long long plat_size(const char *path) {
    wchar_t *p = w(path); if (!p) return -1; H f = CreateFileW(p, 0x80000000u, 7, NULL, 3, 0x80, NULL); free(p);
    if (f == BAD_HANDLE) {
        return -1;
    }
    int64_t n = -1;
    if (!GetFileSizeEx(f, &n)) {
        n = -1;
    }
    CloseHandle(f);
    return n;
}
char *plat_read_tail(const char *path, size_t max, size_t *n) {
    wchar_t *p = w(path); if (!p) return NULL; H f = CreateFileW(p, 0x80000000u, 7, NULL, 3, 0x80, NULL); free(p);
    if (f == BAD_HANDLE) {
        return NULL;
    }
    int64_t sz = 0;
    if (!GetFileSizeEx(f, &sz)) {
        CloseHandle(f);
        return NULL;
    }
    size_t take = (size_t)sz > max ? max : (size_t)sz; char *b = malloc(take + 1); if (!b) { CloseHandle(f); return NULL; }
    if (take < (size_t)sz) SetFilePointerEx(f, sz - (int64_t)take, NULL, 0);
    size_t got = 0; while (got < take) { D k = 0; if (!ReadFile(f, b + got, (D)(take - got > 1048576 ? 1048576 : take - got), &k, NULL) || !k) break; got += k; }
    CloseHandle(f); b[got] = 0; *n = got; return b;
}
int plat_remove(const char *path) { wchar_t *p = w(path); if (!p) return 0; B ok = DeleteFileW(p); free(p); return ok; }
int plat_rename_over(const char *a, const char *b) {
    wchar_t *x = w(a), *y = w(b); int ok = 0; if (x && y) ok = MoveFileExW(x, y, 1); free(x); free(y); return ok;
}

/* ---- running the engine ---- */
static int quote(wchar_t *line, size_t cap, size_t *at, const wchar_t *arg) {   /* CommandLineToArgvW-compatible quoting */
    size_t p = *at; if (p + 3 >= cap) return 0; if (p) line[p++] = L' '; line[p++] = L'"';
    for (;;) {
        size_t sl = 0; while (*arg == L'\\') { sl++; arg++; }
        if (!*arg) { for (size_t i = 0; i < sl * 2; i++) { if (p + 3 >= cap) return 0; line[p++] = L'\\'; } break; }
        if (*arg == L'"') { for (size_t i = 0; i < sl * 2 + 1; i++) { if (p + 3 >= cap) return 0; line[p++] = L'\\'; } }
        else for (size_t i = 0; i < sl; i++) { if (p + 3 >= cap) return 0; line[p++] = L'\\'; }
        if (p + 3 >= cap) {
            return 0;
        }
        line[p++] = *arg++;
    }
    line[p++] = L'"'; line[p] = 0; *at = p; return 1;
}
int plat_run(const char *exe, const char *const *argv, int argc, const char *cwd, char **out, size_t *outlen, int *code, int timeout_ms) {
    wchar_t *we = w(exe), *wc = cwd ? w(cwd) : NULL, *line = malloc(16384 * sizeof *line);      /* cwd may be NULL: inherit */ size_t at = 0, used = 0, cap = 8192; char *buf = malloc(cap);
    H rd = NULL, wr = NULL, nul = BAD_HANDLE; Proc pi; Startup si; SAttrs sa; int ok = 0, killed = 0;
    memset(&pi, 0, sizeof pi); memset(&si, 0, sizeof si); sa.nLength = sizeof sa; sa.desc = NULL; sa.inherit = 1; *out = NULL; *outlen = 0; *code = -1;
    if (!we || (cwd && !wc) || !line || !buf || !quote(line, 16384, &at, we)) goto done;
    for (int i = 0; i < argc; i++) { wchar_t *a = w(argv[i]); int q = a && quote(line, 16384, &at, a); free(a); if (!q) goto done; }
    if (!CreatePipe(&rd, &wr, &sa, 0) || !SetHandleInformation(rd, 1, 0)) goto done;
    { wchar_t nulname[] = {'N', 'U', 'L', 0}; nul = CreateFileW(nulname, 0xc0000000u, 3, &sa, 3, 0, NULL); }
    if (nul == BAD_HANDLE) goto done;
    si.cb = sizeof si; si.flags = 0x101; si.show = 0; si.in = nul; si.out = wr; si.err = wr;
    if (!CreateProcessW(we, line, NULL, NULL, 1, 0x08000000u, NULL, wc, &si, &pi)) goto done;
    CloseHandle(wr); wr = NULL;
    {
        unsigned long long t0 = GetTickCount64(); int finished = 0;
        for (;;) {
            D avail = 0;
            if (!PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL)) break;            /* pipe closed: all output received */
            if (avail) {
                D want = avail > 65536 ? 65536 : avail, k = 0; if (used + want + 1 > cap) { cap = (cap * 2 > used + want + 1) ? cap * 2 : used + want + 1; char *m = realloc(buf, cap); if (!m) goto done; buf = m; }
                if (!ReadFile(rd, buf + used, want, &k, NULL) || !k) break;
                if (used + k <= 8u * 1024u * 1024u) used += k;
                continue;
            }
            if (finished) break;
            if (WaitForSingleObject(pi.proc, 0) == 0) { finished = 1; continue; }   /* one more pass to drain */
            if (GetTickCount64() - t0 > (unsigned long long)timeout_ms) { TerminateProcess(pi.proc, 1); killed = 1; break; }
            Sleep(15);
        }
        D st = 1; WaitForSingleObject(pi.proc, 5000); if (!GetExitCodeProcess(pi.proc, &st)) st = 1;
        *code = killed ? -2 : (int)st; buf[used] = 0; *out = buf; *outlen = used; buf = NULL; ok = 1;
    }
done:
    if (wr) {
        CloseHandle(wr);
    }
    if (rd) {
        CloseHandle(rd);
    }
    if (nul != BAD_HANDLE) {
        CloseHandle(nul);
    }
    if (pi.thread) {
        CloseHandle(pi.thread);
    }
    if (pi.proc) {
        CloseHandle(pi.proc);
    }
    free(we); free(wc); free(line); free(buf); return ok;
}


/* ---- collector support ---- */
typedef struct { uint32_t n; uintptr_t a[64]; } FdSet;           /* Winsock fd_set */
typedef struct { int32_t sec, usec; } TimeVal;
int plat_tcp_probe(uint32_t ip, int port, int ms) {
    uintptr_t s = socket(2, 1, 6); if (s == SOCK_BAD) return 0;
    D one = 1; ioctlsocket(s, (int32_t)0x8004667e, &one);                                  /* FIONBIO: do not block in connect */
    SockAddr a; memset(&a, 0, sizeof a); a.family = 2; a.port = htons((uint16_t)port);
    ((unsigned char *)&a.addr)[0] = (unsigned char)(ip >> 24); ((unsigned char *)&a.addr)[1] = (unsigned char)(ip >> 16);
    ((unsigned char *)&a.addr)[2] = (unsigned char)(ip >> 8); ((unsigned char *)&a.addr)[3] = (unsigned char)ip;
    int ok = 0;
    if (connect(s, &a, (int)sizeof a) == 0) ok = 1;
    else if (WSAGetLastError() == 10035) {                                                   /* WSAEWOULDBLOCK: wait for the outcome */
        FdSet w, e; memset(&w, 0, sizeof w); memset(&e, 0, sizeof e); w.n = 1; w.a[0] = s; e.n = 1; e.a[0] = s;
        TimeVal tv = {ms / 1000, (ms % 1000) * 1000};
        if (select(0, NULL, &w, &e, &tv) > 0) ok = w.n > 0 && e.n == 0;                      /* a refused connection shows up in the error set */
    }
    closesocket(s); return ok;
}
long long plat_epoch(void) { uint64_t ft = 0; GetSystemTimeAsFileTime(&ft); return (long long)(ft / 10000000ull) - 11644473600ll; }
void plat_local_from_epoch(long long e, int *y, int *mo, int *d, int *h, int *mi, int *s) {
    uint64_t ft = (uint64_t)(e + 11644473600ll) * 10000000ull; uint16_t u[8] = {0}, l[8] = {0};
    if (!FileTimeToSystemTime(&ft, u) || !SystemTimeToTzSpecificLocalTime(NULL, u, l)) memcpy(l, u, sizeof l);
    *y = l[0]; *mo = l[1]; *d = l[3]; *h = l[4]; *mi = l[5]; *s = l[6];
}
typedef struct { D attr; D ct[2], at[2], wt[2]; D sh, sl, r0, r1; wchar_t name[260]; wchar_t alt[14]; } Find;   /* WIN32_FIND_DATAW */
int plat_list_dir(const char *dir, plat_list_fn fn, void *ctx) {
    wchar_t *d = w(dir); if (!d) return 0; size_t L = wlen(d); wchar_t *pat = malloc((L + 3) * sizeof *pat); if (!pat) { free(d); return 0; }
    memcpy(pat, d, L * sizeof *pat); pat[L] = L'\\'; pat[L + 1] = L'*'; pat[L + 2] = 0; free(d);
    Find f; H h = FindFirstFileW(pat, &f); free(pat); if (h == BAD_HANDLE) return 0;
    do {
        if (f.attr & 0x10) continue;                                                         /* folders */
        char name[800]; u8(f.name, name, sizeof name);
        uint64_t wt = (uint64_t)f.wt[1] << 32 | f.wt[0];
        fn(name, (long long)((uint64_t)f.sh << 32 | f.sl), (long long)(wt / 10000000ull) - 11644473600ll, ctx);
    } while (FindNextFileW(h, &f));
    FindClose(h); return 1;
}
static char g_args[16][520]; static int g_nargs = -1;
static void parse_cmdline(void) {                                                            /* CommandLineToArgvW rules, UTF-8 out */
    wchar_t *c = GetCommandLineW(); g_nargs = 0;
    while (*c && g_nargs < 16) {
        while (*c == L' ' || *c == L'\t') c++;
        if (!*c) break;
        wchar_t tmp[520]; size_t n = 0; int inq = 0;
        while (*c && (inq || (*c != L' ' && *c != L'\t'))) {
            size_t bs = 0; while (*c == L'\\') { bs++; c++; }
            if (*c == L'"') { for (size_t i = 0; i < bs / 2 && n < 518; i++) tmp[n++] = L'\\'; if (bs % 2) { if (n < 518) tmp[n++] = L'"'; } else inq = !inq; c++; }
            else { for (size_t i = 0; i < bs && n < 518; i++) tmp[n++] = L'\\'; if (*c) { if (n < 518) tmp[n++] = *c; c++; } }
        }
        tmp[n] = 0; u8(tmp, g_args[g_nargs++], sizeof g_args[0]);
    }
}
int plat_argc(void) { if (g_nargs < 0) parse_cmdline(); return g_nargs; }
const char *plat_arg(int i) { if (g_nargs < 0) parse_cmdline(); return i >= 0 && i < g_nargs ? g_args[i] : ""; }
typedef struct { D cb, mask; H hwnd; const wchar_t *verb, *file, *params, *dir; int show; H inst; void *idl; const wchar_t *cls; H hkey; D hot; H icon; H proc; } ShExec;
/* Windows x64 sizes of the hand-declared structures: a mismatch would only show up as a crash on a real PC, so the build checks them. */
_Static_assert(sizeof(ShExec) == 112, "SHELLEXECUTEINFOW must be 112 bytes on x64");
_Static_assert(sizeof(Find) == 592, "WIN32_FIND_DATAW must be 592 bytes");
_Static_assert(sizeof(FdSet) == 520, "fd_set (FD_SETSIZE 64) must be 520 bytes on x64");
_Static_assert(sizeof(TimeVal) == 8, "timeval must be 8 bytes");
int plat_run_elevated(const char *exe, const char *const *argv, int argc, int *code, int timeout_ms) {
    wchar_t *we = w(exe), *line = malloc(8192 * sizeof *line); size_t at = 0; int ok = 0; ShExec x; memset(&x, 0, sizeof x); *code = -1;
    if (!we || !line) goto done;
    line[0] = 0;
    for (int i = 0; i < argc; i++) { wchar_t *a = w(argv[i]); int q = a && quote(line, 8192, &at, a); free(a); if (!q) goto done; }
    { static const wchar_t runas[] = {'r','u','n','a','s',0}; x.cb = sizeof x; x.mask = 0x40; x.verb = runas; x.file = we; x.params = line; x.show = 0; }
    if (!ShellExecuteExW(&x) || !x.proc) goto done;                                          /* UAC declined, or could not start */
    if (WaitForSingleObject(x.proc, (D)timeout_ms) == 0) { D st = 1; if (GetExitCodeProcess(x.proc, &st)) *code = (int)st; ok = 1; }
    CloseHandle(x.proc);
done:
    free(we); free(line); return ok;
}

/* ---- UI window, misc ---- */
const char *plat_fallback_dir(void) {
    static char out[1200]; wchar_t p[1000]; wchar_t name[] = {'L','O','C','A','L','A','P','P','D','A','T','A',0};
    D n = GetEnvironmentVariableW(name, p, 1000); if (!n || n >= 1000) return "C:\\Users\\Public"; u8(p, out, sizeof out); return out;
}
int plat_getenv(const char *name, char *buf, size_t cap) {
    wchar_t *n = w(name); wchar_t v[1200]; if (!n) return 0; D k = GetEnvironmentVariableW(n, v, 1200); free(n);
    if (!k || k >= 1200) {
        return 0;
    }
    u8(v, buf, cap);
    return 1;
}
static int spawn_cmd(const char *exe_utf8, const char *line_utf8) {
    wchar_t *e = exe_utf8 ? w(exe_utf8) : NULL, *l = w(line_utf8); Startup si; Proc pi; memset(&si, 0, sizeof si); memset(&pi, 0, sizeof pi);
    si.cb = sizeof si; int ok = l && CreateProcessW(e, l, NULL, NULL, 0, 0x08000000u, NULL, NULL, &si, &pi) ? 1 : 0;
    if (ok) { CloseHandle(pi.thread); CloseHandle(pi.proc); } free(e); free(l); return ok;
}
int plat_open_ui(const char *url, const char *profile) {
    static const char *const rel[] = {"\\Microsoft\\Edge\\Application\\msedge.exe", "\\Google\\Chrome\\Application\\chrome.exe"};
    static const char *const env[] = {"ProgramFiles(x86)", "ProgramFiles", "LocalAppData"};
    for (int r = 0; r < 2; r++) for (int e = 0; e < 3; e++) {
        char base[1100], exe[1300]; if (!plat_getenv(env[e], base, sizeof base)) continue;
        size_t a = strlen(base), b = strlen(rel[r]); if (a + b + 1 > sizeof exe) continue;
        memcpy(exe, base, a); memcpy(exe + a, rel[r], b + 1); if (!plat_exists(exe)) continue;
        char line[3200]; size_t n = 0; const char *parts[] = {"\"", exe, "\" --app=", url, " --window-size=1280,840 --user-data-dir=\"", profile,
                                                              "\" --no-first-run --no-default-browser-check --disable-features=Translate"};
        for (size_t i = 0; i < sizeof parts / sizeof *parts; i++) { size_t k = strlen(parts[i]); if (n + k + 1 > sizeof line) goto next; memcpy(line + n, parts[i], k); n += k; }
        line[n] = 0; if (spawn_cmd(exe, line)) return 1;
    next:;
    }
    char line[400]; const char *p1 = "cmd.exe /c start \"\" \"", *p2 = "\""; size_t a = strlen(p1), b = strlen(url);
    if (a + b + 2 < sizeof line) { memcpy(line, p1, a); memcpy(line + a, url, b); memcpy(line + a + b, p2, 2); spawn_cmd(NULL, line); }
    return 0;
}
int plat_single_instance(void) {
    /* A portable copy has its own data and port file. Lock each installation,
     * so an isolated test/update copy cannot hijack another copy's window. */
    const char *path=plat_exe_path();uint64_t hash=1469598103934665603ULL;
    for(const unsigned char *p=(const unsigned char *)path;*p;p++){unsigned char c=*p;if(c>='A'&&c<='Z')c=(unsigned char)(c+32);hash^=c;hash*=1099511628211ULL;}
    wchar_t name[64]=L"Local\\EpsonResetterPro-";size_t n=wlen(name);const wchar_t hex[]=L"0123456789abcdef";
    for(int i=0;i<16;i++)name[n+i]=hex[(hash>>((15-i)*4))&15];
    name[n+16]=0;
    H m = CreateMutexW(NULL, 0, name); return m && GetLastError() != 183;
}
unsigned plat_pid(void) { return (unsigned)GetCurrentProcessId(); }
int plat_launch_background(const char *exe, const char *const *argv, int argc, const char *cwd) {
    wchar_t *we=w(exe), *wc=cwd?w(cwd):NULL, *line=malloc(16384*sizeof *line);size_t at=0;int ok=0;Startup si;Proc pi;
    memset(&si,0,sizeof si);memset(&pi,0,sizeof pi);
    if(!we||!line||(cwd&&!wc)||!quote(line,16384,&at,we))goto done;
    for(int i=0;i<argc;i++){wchar_t *a=w(argv[i]);int q=a&&quote(line,16384,&at,a);free(a);if(!q)goto done;}
    si.cb=sizeof si;si.flags=1;si.show=0;
    ok=CreateProcessW(we,line,NULL,NULL,0,0x08000000u,NULL,wc,&si,&pi);
    if(ok){CloseHandle(pi.thread);CloseHandle(pi.proc);}
done: free(we);free(wc);free(line);return ok;
}
static const wchar_t github_credential[]=L"EpsonResetterPro:github:reymarklaridabspi/epson-resetter";
int plat_github_token_save(const char *token) {
    if(!*token)return CredDeleteW(github_credential,1,0)||GetLastError()==1168;
    Credential c;memset(&c,0,sizeof c);c.type=1;c.target=(wchar_t *)github_credential;c.size=(D)strlen(token);c.blob=(unsigned char *)token;c.persist=2;c.user=L"GitHub release access";
    return CredWriteW(&c,0);
}
int plat_github_token_present(void) { Credential *c=NULL;if(!CredReadW(github_credential,1,0,&c))return 0;CredFree(c);return 1; }
void plat_fatal(const char *msg) { wchar_t *m = w(msg); wchar_t t[] = {'E','p','s','o','n',' ','R','e','s','e','t','t','e','r',' ','P','r','o',0}; MessageBoxW(NULL, m ? m : t, t, 0x10); free(m); }
void app_start(void) { ExitProcess((D)erp_main()); }
#endif
