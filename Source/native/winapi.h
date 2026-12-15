#ifndef ERP_WINAPI_H
#define ERP_WINAPI_H
/* Hand-written Win32/Winsock declarations (x64, Microsoft calling convention) for the freestanding build. */
#include <stddef.h>
#include <stdint.h>
typedef void *H; typedef uint32_t D; typedef int B;
typedef struct { D nLength; void *desc; B inherit; } SAttrs;
typedef struct { D cb; wchar_t *r1, *desktop, *title; D x, y, w, h, cx, cy, fill, flags; uint16_t show, r2; unsigned char *r3; H in, out, err; } Startup;
typedef struct { H proc, thread; D pid, tid; } Proc;
typedef struct { uint16_t family, port; uint32_t addr; unsigned char zero[8]; } SockAddr;
#define BAD_HANDLE ((H)(intptr_t)-1)
extern D GetModuleFileNameW(H, wchar_t *, D); extern void ExitProcess(D); extern D GetLastError(void);
extern unsigned long long GetTickCount64(void); extern void GetLocalTime(void *); extern void Sleep(D);
extern H CreateMutexW(void *, B, const wchar_t *); extern B ReleaseMutex(H); extern B CloseHandle(H);
extern D GetCurrentProcessId(void);
typedef struct { D flags, type; wchar_t *target, *comment; uint64_t written; D size; unsigned char *blob; D persist, count; void *attributes; wchar_t *alias, *user; } Credential;
extern B CredWriteW(const Credential *, D); extern B CredReadW(const wchar_t *, D, D, Credential **);
extern B CredDeleteW(const wchar_t *, D, D); extern void CredFree(void *);
extern D GetFileAttributesW(const wchar_t *); extern B CreateDirectoryW(const wchar_t *, void *);
extern B MoveFileExW(const wchar_t *, const wchar_t *, D); extern B DeleteFileW(const wchar_t *);
extern H CreateFileW(const wchar_t *, D, D, void *, D, D, H); extern B ReadFile(H, void *, D, D *, void *);
extern B WriteFile(H, const void *, D, D *, void *); extern B FlushFileBuffers(H);
extern B GetFileSizeEx(H, int64_t *); extern B SetFilePointerEx(H, int64_t, int64_t *, D);
extern B CreatePipe(H *, H *, SAttrs *, D); extern B SetHandleInformation(H, D, D); extern B PeekNamedPipe(H, void *, D, D *, D *, D *);
extern B CreateProcessW(const wchar_t *, wchar_t *, void *, void *, B, D, void *, const wchar_t *, Startup *, Proc *);
extern D WaitForSingleObject(H, D); extern B GetExitCodeProcess(H, D *); extern B TerminateProcess(H, D);
extern H CreateThread(void *, size_t, D (*)(void *), void *, D, D *);
extern int MultiByteToWideChar(D, D, const char *, int, wchar_t *, int);
extern int WideCharToMultiByte(D, D, const wchar_t *, int, char *, int, const char *, B *);
extern D GetEnvironmentVariableW(const wchar_t *, wchar_t *, D);
extern int MessageBoxW(H, const wchar_t *, const wchar_t *, D);
extern int WSAStartup(uint16_t, void *); extern uintptr_t socket(int, int, int);
extern int bind(uintptr_t, const void *, int); extern int listen(uintptr_t, int); extern uintptr_t accept(uintptr_t, void *, int *);
extern int recv(uintptr_t, void *, int, int); extern int send(uintptr_t, const void *, int, int); extern int closesocket(uintptr_t);
extern int setsockopt(uintptr_t, int, int, const void *, int); extern int getsockname(uintptr_t, void *, int *);
extern int sendto(uintptr_t, const void *, int, int, const void *, int); extern int recvfrom(uintptr_t, void *, int, int, void *, int *);
extern int WSAIoctl(uintptr_t, D, void *, D, void *, D, D *, void *, void *); extern int WSAGetLastError(void);
extern uint16_t htons(uint16_t); extern uint16_t ntohs(uint16_t);
extern void GetSystemTimeAsFileTime(void *); extern B FileTimeToSystemTime(const void *, void *); extern B SystemTimeToTzSpecificLocalTime(const void *, const void *, void *);
extern H FindFirstFileW(const wchar_t *, void *); extern B FindNextFileW(H, void *); extern B FindClose(H); extern wchar_t *GetCommandLineW(void);
extern int connect(uintptr_t, const void *, int); extern int ioctlsocket(uintptr_t, int32_t, D *); extern int select(int, void *, void *, void *, const void *);
extern B ShellExecuteExW(void *);
extern long BCryptGenRandom(H, unsigned char *, D, D);
#endif
