#define _WIN32_WINNT 0x0501
#define WINVER 0x0501
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <psapi.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <errno.h>

/* ---- SRWLOCK emulated via CRITICAL_SECTION allocated on first use ---- */
static CRITICAL_SECTION g_srw_init_cs;
static volatile LONG g_srw_init_done = 0;

static void ensure_srw_init(void) {
    if (InterlockedCompareExchange(&g_srw_init_done, 0, 0) == 2) return;
    if (InterlockedCompareExchange(&g_srw_init_done, 1, 0) == 0) {
        InitializeCriticalSection(&g_srw_init_cs);
        InterlockedExchange(&g_srw_init_done, 2);
    } else {
        while (InterlockedCompareExchange(&g_srw_init_done, 0, 0) != 2) Sleep(0);
    }
}

static CRITICAL_SECTION* get_srw_cs(void** lock) {
    void* cur = InterlockedCompareExchangePointer(lock, NULL, NULL);
    if (!cur) {
        ensure_srw_init();
        EnterCriticalSection(&g_srw_init_cs);
        cur = *lock;
        if (!cur) {
            CRITICAL_SECTION* cs = (CRITICAL_SECTION*)malloc(sizeof(CRITICAL_SECTION));
            InitializeCriticalSection(cs);
            InterlockedExchangePointer(lock, cs);
            cur = cs;
        }
        LeaveCriticalSection(&g_srw_init_cs);
    }
    return (CRITICAL_SECTION*)cur;
}

void WINAPI xp_InitializeSRWLock(void** lock) { *lock = NULL; }
void WINAPI xp_AcquireSRWLockExclusive(void** lock) { EnterCriticalSection(get_srw_cs(lock)); }
void WINAPI xp_ReleaseSRWLockExclusive(void** lock) { LeaveCriticalSection(get_srw_cs(lock)); }
BOOLEAN WINAPI xp_TryAcquireSRWLockExclusive(void** lock) { return TryEnterCriticalSection(get_srw_cs(lock)) ? TRUE : FALSE; }
void WINAPI xp_AcquireSRWLockShared(void** lock) { EnterCriticalSection(get_srw_cs(lock)); }
void WINAPI xp_ReleaseSRWLockShared(void** lock) { LeaveCriticalSection(get_srw_cs(lock)); }

/* ---- CONDITION_VARIABLE emulated via Waiter list ---- */
typedef struct XpCvWaiter {
    HANDLE ev;
    struct XpCvWaiter* next;
} XpCvWaiter;

typedef struct XpCvState {
    CRITICAL_SECTION cs;
    XpCvWaiter* head;
    XpCvWaiter* tail;
} XpCvState;

static XpCvState* get_cv_state(void** cv) {
    void* cur = InterlockedCompareExchangePointer(cv, NULL, NULL);
    if (!cur) {
        ensure_srw_init();
        EnterCriticalSection(&g_srw_init_cs);
        cur = *cv;
        if (!cur) {
            XpCvState* st = (XpCvState*)calloc(1, sizeof(XpCvState));
            InitializeCriticalSection(&st->cs);
            InterlockedExchangePointer(cv, st);
            cur = st;
        }
        LeaveCriticalSection(&g_srw_init_cs);
    }
    return (XpCvState*)cur;
}

BOOL WINAPI xp_SleepConditionVariableSRW(void** cv, void** srw, DWORD ms, ULONG flags) {
    (void)flags;
    XpCvState* st = get_cv_state(cv);
    XpCvWaiter w;
    w.ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    w.next = NULL;
    EnterCriticalSection(&st->cs);
    if (st->tail) st->tail->next = &w;
    else st->head = &w;
    st->tail = &w;
    LeaveCriticalSection(&st->cs);

    xp_ReleaseSRWLockExclusive(srw);
    DWORD r = WaitForSingleObject(w.ev, ms);
    if (r != WAIT_OBJECT_0) {
        EnterCriticalSection(&st->cs);
        XpCvWaiter* prev = NULL;
        XpCvWaiter* cur = st->head;
        while (cur) {
            if (cur == &w) {
                if (prev) prev->next = cur->next;
                else st->head = cur->next;
                if (st->tail == cur) st->tail = prev;
                break;
            }
            prev = cur;
            cur = cur->next;
        }
        LeaveCriticalSection(&st->cs);
    }
    CloseHandle(w.ev);
    xp_AcquireSRWLockExclusive(srw);
    if (r == WAIT_TIMEOUT) { SetLastError(ERROR_TIMEOUT); return FALSE; }
    return TRUE;
}

void WINAPI xp_WakeConditionVariable(void** cv) {
    XpCvState* st = get_cv_state(cv);
    EnterCriticalSection(&st->cs);
    XpCvWaiter* w = st->head;
    if (w) {
        st->head = w->next;
        if (!st->head) st->tail = NULL;
        SetEvent(w->ev);
    }
    LeaveCriticalSection(&st->cs);
}

void WINAPI xp_WakeAllConditionVariable(void** cv) {
    XpCvState* st = get_cv_state(cv);
    EnterCriticalSection(&st->cs);
    XpCvWaiter* w = st->head;
    st->head = st->tail = NULL;
    while (w) {
        XpCvWaiter* next = w->next;
        SetEvent(w->ev);
        w = next;
    }
    LeaveCriticalSection(&st->cs);
}

/* ---- InitOnceExecuteOnce ---- */
typedef BOOL (WINAPI *XP_INIT_ONCE_FN)(void*, void*, void**);
BOOL WINAPI xp_InitOnceExecuteOnce(volatile LONG* once, XP_INIT_ONCE_FN fn, void* param, void** ctx) {
    for (;;) {
        LONG st = InterlockedCompareExchange(once, 1, 0);
        if (st == 2) return TRUE;
        if (st == 0) {
            BOOL ok = fn((void*)once, param, ctx);
            InterlockedExchange(once, ok ? 2 : 0);
            return ok;
        }
        Sleep(0);
    }
}

/* ---- FLS mapped to TLS ---- */
DWORD WINAPI xp_FlsAlloc(void (WINAPI *cb)(void*)) { (void)cb; return TlsAlloc(); }
void* WINAPI xp_FlsGetValue(DWORD idx) { return TlsGetValue(idx); }
BOOL WINAPI xp_FlsSetValue(DWORD idx, void* val) { return TlsSetValue(idx, val); }
BOOL WINAPI xp_FlsFree(DWORD idx) { return TlsFree(idx); }

/* ---- Misc kernel32 Vista+ ---- */
DWORD WINAPI xp_GetActiveProcessorCount(WORD group) {
    (void)group;
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return si.dwNumberOfProcessors;
}

DWORD WINAPI xp_GetThreadId(HANDLE hThread) {
    (void)hThread;
    return GetCurrentThreadId();
}

BOOL WINAPI xp_K32EnumProcessModules(HANDLE p, HMODULE* mods, DWORD cb, LPDWORD needed) {
    return EnumProcessModules(p, mods, cb, needed);
}

/* ---- GetTickCount64 (rollover-safe 64-bit wrapper around GetTickCount) ---- */
ULONGLONG WINAPI xp_GetTickCount64(void) {
    static CRITICAL_SECTION cs;
    static volatile LONG init = 0;
    static DWORD last = 0;
    static ULONGLONG high = 0;
    if (InterlockedCompareExchange(&init, 0, 0) != 2) {
        if (InterlockedCompareExchange(&init, 1, 0) == 0) {
            InitializeCriticalSection(&cs);
            last = GetTickCount();
            InterlockedExchange(&init, 2);
        } else {
            while (InterlockedCompareExchange(&init, 0, 0) != 2) Sleep(0);
        }
    }
    EnterCriticalSection(&cs);
    DWORD now = GetTickCount();
    if (now < last) high += 0x100000000ULL;
    last = now;
    ULONGLONG res = high | (ULONGLONG)now;
    LeaveCriticalSection(&cs);
    return res;
}

/* ---- CompareStringOrdinal ---- */
static wchar_t xp_ascii_upper(wchar_t c) {
    return (c >= L'a' && c <= L'z') ? (wchar_t)(c - L'a' + L'A') : c;
}

int WINAPI xp_CompareStringOrdinal(LPCWSTR s1, int c1, LPCWSTR s2, int c2, BOOL ignoreCase) {
    if (!s1 && c1 == 0) s1 = L"";
    if (!s2 && c2 == 0) s2 = L"";
    if (c1 < 0) c1 = (int)wcslen(s1);
    if (c2 < 0) c2 = (int)wcslen(s2);
    int n = c1 < c2 ? c1 : c2;
    for (int i = 0; i < n; ++i) {
        wchar_t a = s1[i], b = s2[i];
        if (ignoreCase) {
            a = xp_ascii_upper(a);
            b = xp_ascii_upper(b);
            if (a >= 128 && b >= 128) {
                a = towupper(a);
                b = towupper(b);
            }
        }
        if (a < b) return CSTR_LESS_THAN;
        if (a > b) return CSTR_GREATER_THAN;
    }
    if (c1 < c2) return CSTR_LESS_THAN;
    if (c1 > c2) return CSTR_GREATER_THAN;
    return CSTR_EQUAL;
}

HRESULT WINAPI xp_SetThreadDescription(HANDLE hThread, PCWSTR lpThreadDescription) {
    (void)hThread; (void)lpThreadDescription;
    return S_OK;
}

HRESULT WINAPI xp_GetThreadDescription(HANDLE hThread, PWSTR* ppszThreadDescription) {
    (void)hThread;
    if (ppszThreadDescription) *ppszThreadDescription = NULL;
    return E_NOTIMPL;
}

BOOL WINAPI xp_CancelIoEx(HANDLE hFile, LPOVERLAPPED lpOverlapped) {
    (void)lpOverlapped;
    return CancelIo(hFile);
}

/* ---- WSAPoll emulated via select() ---- */
typedef struct XpPollFd {
    SOCKET fd;
    SHORT events;
    SHORT revents;
} XpPollFd;

#ifndef XP_POLLRDNORM
#define XP_POLLRDNORM 0x0100
#define XP_POLLWRNORM 0x0010
#define XP_POLLERR    0x0001
#define XP_POLLHUP    0x0002
#endif

int WSAAPI xp_WSAPoll(void* fdArray, ULONG fds, INT timeout) {
    XpPollFd* arr = (XpPollFd*)fdArray;
    if (!arr && fds > 0) return SOCKET_ERROR;
    fd_set rfds, wfds, efds;
    FD_ZERO(&rfds);
    FD_ZERO(&wfds);
    FD_ZERO(&efds);
    ULONG count = 0;
    for (ULONG i = 0; i < fds; ++i) {
        arr[i].revents = 0;
        if (arr[i].fd == INVALID_SOCKET) continue;
        if (arr[i].events & (XP_POLLRDNORM | 0x0200)) FD_SET(arr[i].fd, &rfds);
        if (arr[i].events & XP_POLLWRNORM) FD_SET(arr[i].fd, &wfds);
        FD_SET(arr[i].fd, &efds);
        ++count;
    }
    if (count == 0) {
        if (timeout > 0) Sleep((DWORD)timeout);
        return 0;
    }
    struct timeval tv, *ptv = NULL;
    if (timeout >= 0) {
        tv.tv_sec = timeout / 1000;
        tv.tv_usec = (timeout % 1000) * 1000;
        ptv = &tv;
    }
    int r = select(0, &rfds, &wfds, &efds, ptv);
    if (r <= 0) return r;
    int ready = 0;
    for (ULONG i = 0; i < fds; ++i) {
        if (arr[i].fd == INVALID_SOCKET) continue;
        if (FD_ISSET(arr[i].fd, &rfds)) arr[i].revents |= XP_POLLRDNORM;
        if (FD_ISSET(arr[i].fd, &wfds)) arr[i].revents |= XP_POLLWRNORM;
        if (FD_ISSET(arr[i].fd, &efds)) arr[i].revents |= XP_POLLERR;
        if (arr[i].revents) ++ready;
    }
    return ready;
}

INT WSAAPI xp_inet_pton(INT family, PCSTR pszAddrString, PVOID pAddrBuf) {
    if (!pszAddrString || !pAddrBuf) return 0;
    if (family == AF_INET) {
        struct sockaddr_in sa;
        INT len = sizeof(sa);
        char copy[64];
        size_t n = strlen(pszAddrString);
        if (n >= sizeof(copy)) return 0;
        memcpy(copy, pszAddrString, n + 1);
        /* Reject non-strict forms by validating with inet_addr or WSAStringToAddressA */
        memset(&sa, 0, sizeof(sa));
        if (WSAStringToAddressA(copy, AF_INET, NULL, (struct sockaddr*)&sa, &len) == 0) {
            /* Ensure no port was parsed */
            if (strchr(copy, ':') != NULL) return 0;
            memcpy(pAddrBuf, &sa.sin_addr, sizeof(struct in_addr));
            return 1;
        }
        return 0;
    }
    if (family == AF_INET6) {
        struct sockaddr_in6 sa6;
        INT len = sizeof(sa6);
        char copy[128];
        size_t n = strlen(pszAddrString);
        if (n >= sizeof(copy)) return 0;
        memcpy(copy, pszAddrString, n + 1);
        memset(&sa6, 0, sizeof(sa6));
        if (WSAStringToAddressA(copy, AF_INET6, NULL, (struct sockaddr*)&sa6, &len) == 0) {
            memcpy(pAddrBuf, &sa6.sin6_addr, sizeof(struct in6_addr));
            return 1;
        }
        return 0;
    }
    WSASetLastError(WSAEAFNOSUPPORT);
    return -1;
}

PCSTR WSAAPI xp_inet_ntop(INT family, const void* pAddr, PSTR pStringBuf, size_t StringBufSize) {
    if (!pAddr || !pStringBuf || StringBufSize == 0) return NULL;
    if (family == AF_INET) {
        struct sockaddr_in sa;
        memset(&sa, 0, sizeof(sa));
        sa.sin_family = AF_INET;
        memcpy(&sa.sin_addr, pAddr, sizeof(struct in_addr));
        DWORD len = (DWORD)StringBufSize;
        if (WSAAddressToStringA((struct sockaddr*)&sa, sizeof(sa), NULL, pStringBuf, &len) == 0)
            return pStringBuf;
        return NULL;
    }
    if (family == AF_INET6) {
        struct sockaddr_in6 sa6;
        memset(&sa6, 0, sizeof(sa6));
        sa6.sin6_family = AF_INET6;
        memcpy(&sa6.sin6_addr, pAddr, sizeof(struct in6_addr));
        DWORD len = (DWORD)StringBufSize;
        if (WSAAddressToStringA((struct sockaddr*)&sa6, sizeof(sa6), NULL, pStringBuf, &len) == 0)
            return pStringBuf;
        return NULL;
    }
    WSASetLastError(WSAEAFNOSUPPORT);
    return NULL;
}

/* ---- msvcrt XP missing ---- */
errno_t __cdecl xp_wcrtomb_s(size_t* retval, char* dst, size_t dstsz, wchar_t wc, mbstate_t* ps) {
    (void)ps;
    if (!dst || dstsz == 0) { if (retval) *retval = 0; return EINVAL; }
    int n = WideCharToMultiByte(CP_ACP, 0, &wc, 1, dst, (int)dstsz, NULL, NULL);
    if (n <= 0) { dst[0] = 0; if (retval) *retval = 0; return EILSEQ; }
    if (retval) *retval = (size_t)n;
    return 0;
}

int __cdecl xp_iswalpha_l(wint_t c, _locale_t l) { (void)l; return iswalpha(c); }
int __cdecl xp_iswcntrl_l(wint_t c, _locale_t l) { (void)l; return iswcntrl(c); }
int __cdecl xp_iswdigit_l(wint_t c, _locale_t l) { (void)l; return iswdigit(c); }
int __cdecl xp_iswlower_l(wint_t c, _locale_t l) { (void)l; return iswlower(c); }
int __cdecl xp_iswprint_l(wint_t c, _locale_t l) { (void)l; return iswprint(c); }
int __cdecl xp_iswpunct_l(wint_t c, _locale_t l) { (void)l; return iswpunct(c); }
int __cdecl xp_iswspace_l(wint_t c, _locale_t l) { (void)l; return iswspace(c); }
int __cdecl xp_iswupper_l(wint_t c, _locale_t l) { (void)l; return iswupper(c); }
int __cdecl xp_iswxdigit_l(wint_t c, _locale_t l) { (void)l; return iswxdigit(c); }
wint_t __cdecl xp_towlower_l(wint_t c, _locale_t l) { (void)l; return towlower(c); }
wint_t __cdecl xp_towupper_l(wint_t c, _locale_t l) { (void)l; return towupper(c); }
int __cdecl xp_tolower_l(int c, _locale_t l) { (void)l; return tolower(c); }
int __cdecl xp_toupper_l(int c, _locale_t l) { (void)l; return toupper(c); }
int __cdecl xp_strcoll_l(const char* a, const char* b, _locale_t l) { (void)l; return strcoll(a, b); }
size_t __cdecl xp_strxfrm_l(char* a, const char* b, size_t n, _locale_t l) { (void)l; return strxfrm(a, b, n); }
int __cdecl xp_wcscoll_l(const wchar_t* a, const wchar_t* b, _locale_t l) { (void)l; return wcscoll(a, b); }
size_t __cdecl xp_wcsxfrm_l(wchar_t* a, const wchar_t* b, size_t n, _locale_t l) { (void)l; return wcsxfrm(a, b, n); }
double __cdecl xp_strtod_l(const char* a, char** e, _locale_t l) { (void)l; return strtod(a, e); }
int __cdecl xp_mbtowc_l(wchar_t* p, const char* s, size_t n, _locale_t l) { (void)l; return mbtowc(p, s, n); }

/* GetLocaleInfoEx lives in xp_shims_nls.c (it answers LOCALE_SMONTHDAY too); this TU only exports its name. */
int WINAPI xp_GetLocaleInfoEx(LPCWSTR locale, LCTYPE type, LPWSTR buf, int cch);

/* IAT pointers matching mingw-w64 i686 __imp__ names */
void* xp_imp_01 __asm__("__imp__InitializeSRWLock@4") = (void*)&xp_InitializeSRWLock;
void* xp_imp_02 __asm__("__imp__AcquireSRWLockExclusive@4") = (void*)&xp_AcquireSRWLockExclusive;
void* xp_imp_03 __asm__("__imp__ReleaseSRWLockExclusive@4") = (void*)&xp_ReleaseSRWLockExclusive;
void* xp_imp_04 __asm__("__imp__TryAcquireSRWLockExclusive@4") = (void*)&xp_TryAcquireSRWLockExclusive;
void* xp_imp_05 __asm__("__imp__AcquireSRWLockShared@4") = (void*)&xp_AcquireSRWLockShared;
void* xp_imp_06 __asm__("__imp__ReleaseSRWLockShared@4") = (void*)&xp_ReleaseSRWLockShared;
void* xp_imp_07 __asm__("__imp__SleepConditionVariableSRW@16") = (void*)&xp_SleepConditionVariableSRW;
void* xp_imp_08 __asm__("__imp__WakeConditionVariable@4") = (void*)&xp_WakeConditionVariable;
void* xp_imp_09 __asm__("__imp__WakeAllConditionVariable@4") = (void*)&xp_WakeAllConditionVariable;
void* xp_imp_10 __asm__("__imp__InitOnceExecuteOnce@16") = (void*)&xp_InitOnceExecuteOnce;
void* xp_imp_11 __asm__("__imp__FlsAlloc@4") = (void*)&xp_FlsAlloc;
void* xp_imp_12 __asm__("__imp__FlsGetValue@4") = (void*)&xp_FlsGetValue;
void* xp_imp_13 __asm__("__imp__FlsSetValue@8") = (void*)&xp_FlsSetValue;
void* xp_imp_14 __asm__("__imp__FlsFree@4") = (void*)&xp_FlsFree;
void* xp_imp_15 __asm__("__imp__GetActiveProcessorCount@4") = (void*)&xp_GetActiveProcessorCount;
void* xp_imp_16 __asm__("__imp__GetThreadId@4") = (void*)&xp_GetThreadId;
void* xp_imp_17 __asm__("__imp__GetLocaleInfoEx@16") = (void*)&xp_GetLocaleInfoEx;
void* xp_imp_18 __asm__("__imp__K32EnumProcessModules@16") = (void*)&xp_K32EnumProcessModules;
void* xp_imp_19 __asm__("__imp__GetTickCount64@0") = (void*)&xp_GetTickCount64;
void* xp_imp_20 __asm__("__imp__CompareStringOrdinal@20") = (void*)&xp_CompareStringOrdinal;
void* xp_imp_21 __asm__("__imp__SetThreadDescription@8") = (void*)&xp_SetThreadDescription;
void* xp_imp_22 __asm__("__imp__GetThreadDescription@8") = (void*)&xp_GetThreadDescription;
void* xp_imp_23 __asm__("__imp__CancelIoEx@8") = (void*)&xp_CancelIoEx;
void* xp_imp_24 __asm__("__imp__WSAPoll@12") = (void*)&xp_WSAPoll;
void* xp_imp_25 __asm__("__imp__inet_pton@12") = (void*)&xp_inet_pton;
void* xp_imp_26 __asm__("__imp__inet_ntop@16") = (void*)&xp_inet_ntop;

void* xp_imp_30 __asm__("__imp__wcrtomb_s") = (void*)&xp_wcrtomb_s;
void* xp_imp_31 __asm__("__imp___iswalpha_l") = (void*)&xp_iswalpha_l;
void* xp_imp_32 __asm__("__imp___iswcntrl_l") = (void*)&xp_iswcntrl_l;
void* xp_imp_33 __asm__("__imp___iswdigit_l") = (void*)&xp_iswdigit_l;
void* xp_imp_34 __asm__("__imp___iswlower_l") = (void*)&xp_iswlower_l;
void* xp_imp_35 __asm__("__imp___iswprint_l") = (void*)&xp_iswprint_l;
void* xp_imp_36 __asm__("__imp___iswpunct_l") = (void*)&xp_iswpunct_l;
void* xp_imp_37 __asm__("__imp___iswspace_l") = (void*)&xp_iswspace_l;
void* xp_imp_38 __asm__("__imp___iswupper_l") = (void*)&xp_iswupper_l;
void* xp_imp_39 __asm__("__imp___iswxdigit_l") = (void*)&xp_iswxdigit_l;
void* xp_imp_40 __asm__("__imp___towlower_l") = (void*)&xp_towlower_l;
void* xp_imp_41 __asm__("__imp___towupper_l") = (void*)&xp_towupper_l;
void* xp_imp_42 __asm__("__imp___tolower_l") = (void*)&xp_tolower_l;
void* xp_imp_43 __asm__("__imp___toupper_l") = (void*)&xp_toupper_l;
void* xp_imp_44 __asm__("__imp___strcoll_l") = (void*)&xp_strcoll_l;
void* xp_imp_45 __asm__("__imp___strxfrm_l") = (void*)&xp_strxfrm_l;
void* xp_imp_46 __asm__("__imp___wcscoll_l") = (void*)&xp_wcscoll_l;
void* xp_imp_47 __asm__("__imp___wcsxfrm_l") = (void*)&xp_wcsxfrm_l;
void* xp_imp_48 __asm__("__imp___strtod_l") = (void*)&xp_strtod_l;
void* xp_imp_49 __asm__("__imp___mbtowc_l") = (void*)&xp_mbtowc_l;

__asm__(".globl _InitializeSRWLock@4; _InitializeSRWLock@4 = _xp_InitializeSRWLock@4");
__asm__(".globl _AcquireSRWLockExclusive@4; _AcquireSRWLockExclusive@4 = _xp_AcquireSRWLockExclusive@4");
__asm__(".globl _ReleaseSRWLockExclusive@4; _ReleaseSRWLockExclusive@4 = _xp_ReleaseSRWLockExclusive@4");
__asm__(".globl _TryAcquireSRWLockExclusive@4; _TryAcquireSRWLockExclusive@4 = _xp_TryAcquireSRWLockExclusive@4");
__asm__(".globl _AcquireSRWLockShared@4; _AcquireSRWLockShared@4 = _xp_AcquireSRWLockShared@4");
__asm__(".globl _ReleaseSRWLockShared@4; _ReleaseSRWLockShared@4 = _xp_ReleaseSRWLockShared@4");
__asm__(".globl _SleepConditionVariableSRW@16; _SleepConditionVariableSRW@16 = _xp_SleepConditionVariableSRW@16");
__asm__(".globl _WakeConditionVariable@4; _WakeConditionVariable@4 = _xp_WakeConditionVariable@4");
__asm__(".globl _WakeAllConditionVariable@4; _WakeAllConditionVariable@4 = _xp_WakeAllConditionVariable@4");
__asm__(".globl _InitOnceExecuteOnce@16; _InitOnceExecuteOnce@16 = _xp_InitOnceExecuteOnce@16");
__asm__(".globl _FlsAlloc@4; _FlsAlloc@4 = _xp_FlsAlloc@4");
__asm__(".globl _FlsGetValue@4; _FlsGetValue@4 = _xp_FlsGetValue@4");
__asm__(".globl _FlsSetValue@8; _FlsSetValue@8 = _xp_FlsSetValue@8");
__asm__(".globl _FlsFree@4; _FlsFree@4 = _xp_FlsFree@4");
__asm__(".globl _GetActiveProcessorCount@4; _GetActiveProcessorCount@4 = _xp_GetActiveProcessorCount@4");
__asm__(".globl _GetThreadId@4; _GetThreadId@4 = _xp_GetThreadId@4");
/* _GetLocaleInfoEx@16 is not aliased here: the mingw-w64 import library already carries that name, and our code
 * reaches the shim through XpCompat.h's #define. */
__asm__(".globl _K32EnumProcessModules@16; _K32EnumProcessModules@16 = _xp_K32EnumProcessModules@16");
__asm__(".globl _GetTickCount64@0; _GetTickCount64@0 = _xp_GetTickCount64@0");
__asm__(".globl _CompareStringOrdinal@20; _CompareStringOrdinal@20 = _xp_CompareStringOrdinal@20");
__asm__(".globl _SetThreadDescription@8; _SetThreadDescription@8 = _xp_SetThreadDescription@8");
__asm__(".globl _GetThreadDescription@8; _GetThreadDescription@8 = _xp_GetThreadDescription@8");
__asm__(".globl _CancelIoEx@8; _CancelIoEx@8 = _xp_CancelIoEx@8");
__asm__(".globl _WSAPoll@12; _WSAPoll@12 = _xp_WSAPoll@12");
__asm__(".globl _inet_pton@12; _inet_pton@12 = _xp_inet_pton@12");
__asm__(".globl _inet_ntop@16; _inet_ntop@16 = _xp_inet_ntop@16");
__asm__(".globl _wcrtomb_s; _wcrtomb_s = _xp_wcrtomb_s");
__asm__(".globl __iswalpha_l; __iswalpha_l = _xp_iswalpha_l");
__asm__(".globl __iswcntrl_l; __iswcntrl_l = _xp_iswcntrl_l");
__asm__(".globl __iswdigit_l; __iswdigit_l = _xp_iswdigit_l");
__asm__(".globl __iswlower_l; __iswlower_l = _xp_iswlower_l");
__asm__(".globl __iswprint_l; __iswprint_l = _xp_iswprint_l");
__asm__(".globl __iswpunct_l; __iswpunct_l = _xp_iswpunct_l");
__asm__(".globl __iswspace_l; __iswspace_l = _xp_iswspace_l");
__asm__(".globl __iswupper_l; __iswupper_l = _xp_iswupper_l");
__asm__(".globl __iswxdigit_l; __iswxdigit_l = _xp_iswxdigit_l");
__asm__(".globl __towlower_l; __towlower_l = _xp_towlower_l");
__asm__(".globl __towupper_l; __towupper_l = _xp_towupper_l");
__asm__(".globl __tolower_l; __tolower_l = _xp_tolower_l");
__asm__(".globl __toupper_l; __toupper_l = _xp_toupper_l");
__asm__(".globl __strcoll_l; __strcoll_l = _xp_strcoll_l");
__asm__(".globl __strxfrm_l; __strxfrm_l = _xp_strxfrm_l");
__asm__(".globl __wcscoll_l; __wcscoll_l = _xp_wcscoll_l");
__asm__(".globl __wcsxfrm_l; __wcsxfrm_l = _xp_wcsxfrm_l");
__asm__(".globl __strtod_l; __strtod_l = _xp_strtod_l");
__asm__(".globl __mbtowc_l; __mbtowc_l = _xp_mbtowc_l");

/* ---- Vista+ kernel32/user32 helpers used by the app ---- */

/* UIPI does not exist on XP: every message from a lower-integrity process already reaches the window, so the filter
 * the caller asks for is already in effect. Reporting success keeps the caller's logic unchanged. */
BOOL WINAPI xp_ChangeWindowMessageFilterEx(HWND hwnd, UINT msg, DWORD action, void* changeInfo) {
    (void)hwnd;
    (void)msg;
    (void)action;
    (void)changeInfo;
    return TRUE;
}

/* XP has no per-thread cycle counter; callers use the FALSE return to fall back to GetTickCount64. */
BOOL WINAPI xp_QueryThreadCycleTime(HANDLE thread, PULONGLONG cycles) {
    (void)thread;
    if (cycles) *cycles = 0;
    return FALSE;
}

/* Same contract as QueryFullProcessImageNameW: the buffer receives the full path, *size its length in characters.
 * psapi's GetModuleFileNameExW is the XP-era way to ask another process (or this one) for its image path. */
BOOL WINAPI xp_QueryFullProcessImageNameW(HANDLE process, DWORD flags, LPWSTR exeName, PDWORD size) {
    DWORD n;
    (void)flags;
    if (!exeName || !size) return FALSE;
    n = GetModuleFileNameExW(process, NULL, exeName, *size);
    if (!n) return FALSE;
    *size = n;
    return TRUE;
}

/* ---- Vista+ kernel32: DPI of the system, I/O cancellation, geo names, dynamic time zones ---- */

UINT WINAPI xp_GetDpiForSystem(void) {
    UINT dpi = 96;
    HDC dc = GetDC(NULL);
    if (dc) {
        const int v = GetDeviceCaps(dc, LOGPIXELSY);
        ReleaseDC(NULL, dc);
        if (v > 0) dpi = (UINT)v;
    }
    return dpi;
}

/* XP cannot cancel another thread's synchronous I/O; the caller keeps its flag and gives up on the thread. */
BOOL WINAPI xp_CancelSynchronousIo(HANDLE thread) {
    (void)thread;
    return FALSE;
}

/* Vista+: the friendly name of any location. XP knows only the user's own geo id, which is the country the radio page
 * asks about most of the time; anything else answers 0 and the caller shows the code. */
int WINAPI xp_GetGeoInfoEx(WCHAR* location, int geoType, WCHAR* geoData, int geoDataCount) {
    wchar_t mine[8];
    GEOID id;
    if (!location || !geoData || geoDataCount <= 0) return 0;
    if (GetLocaleInfoW(GetUserDefaultLCID(), LOCALE_SISO3166CTRYNAME, mine, (int)(sizeof mine / sizeof mine[0])) <= 0)
        return 0;
    if (_wcsicmp(mine, location) != 0) return 0;
    id = GetUserGeoID(GEOCLASS_NATION);
    if (id == GEOID_NOT_AVAILABLE) return 0;
    return GetGeoInfoW(id, (GEOTYPE)geoType, geoData, geoDataCount, 0);
}

/* Vista+: the zone with the registry key name that Windows' own settings use. XP has one zone (the system's), so the
 * dynamic form is the static one with no key name and no daylight-disable flag. */
static void dynamicFromStatic(const TIME_ZONE_INFORMATION* tzi, DYNAMIC_TIME_ZONE_INFORMATION* out) {
    memset(out, 0, sizeof *out);
    out->Bias = tzi->Bias;
    memcpy(out->StandardName, tzi->StandardName, sizeof out->StandardName);
    out->StandardDate = tzi->StandardDate;
    out->StandardBias = tzi->StandardBias;
    memcpy(out->DaylightName, tzi->DaylightName, sizeof out->DaylightName);
    out->DaylightDate = tzi->DaylightDate;
    out->DaylightBias = tzi->DaylightBias;
}

DWORD WINAPI xp_GetDynamicTimeZoneInformation(DYNAMIC_TIME_ZONE_INFORMATION* out) {
    TIME_ZONE_INFORMATION tzi;
    const DWORD r = GetTimeZoneInformation(&tzi);
    if (out) dynamicFromStatic(&tzi, out);
    return r;
}

DWORD WINAPI xp_EnumDynamicTimeZoneInformation(DWORD index, DYNAMIC_TIME_ZONE_INFORMATION* out) {
    if (index != 0 || !out) return ERROR_NO_MORE_ITEMS;
    xp_GetDynamicTimeZoneInformation(out);
    return ERROR_SUCCESS;
}

/* No historic rules on XP: the zone's rules as they are now, applied by the static converter. */
BOOL WINAPI xp_SystemTimeToTzSpecificLocalTimeEx(const DYNAMIC_TIME_ZONE_INFORMATION* zone, const SYSTEMTIME* utc,
                                                SYSTEMTIME* local) {
    TIME_ZONE_INFORMATION tzi;
    if (!zone || !utc || !local) return FALSE;
    memset(&tzi, 0, sizeof tzi);
    tzi.Bias = zone->Bias;
    memcpy(tzi.StandardName, zone->StandardName, sizeof tzi.StandardName);
    tzi.StandardDate = zone->StandardDate;
    tzi.StandardBias = zone->StandardBias;
    memcpy(tzi.DaylightName, zone->DaylightName, sizeof tzi.DaylightName);
    tzi.DaylightDate = zone->DaylightDate;
    tzi.DaylightBias = zone->DaylightBias;
    return SystemTimeToTzSpecificLocalTime(&tzi, utc, local);
}

/* ---- BCrypt (CNG) minimal shim: bcrypt.dll is Vista+. FFmpeg's libavutil random_seed.o is the only user
 * (open RNG provider, generate bytes, close); randomness comes from advapi32's CryptGenRandom on XP. ---- */
NTSTATUS WINAPI BCryptOpenAlgorithmProvider(BCRYPT_ALG_HANDLE* phAlgorithm, LPCWSTR pszAlgId, LPCWSTR pszImplementation,
                                       ULONG dwFlags) {
    (void)pszAlgId;
    (void)pszImplementation;
    (void)dwFlags;
    if (phAlgorithm) *phAlgorithm = (BCRYPT_ALG_HANDLE)(size_t)1;
    return 0;
}

NTSTATUS WINAPI BCryptCloseAlgorithmProvider(BCRYPT_ALG_HANDLE hAlgorithm, ULONG dwFlags) {
    (void)hAlgorithm;
    (void)dwFlags;
    return 0;
}

NTSTATUS WINAPI BCryptGenRandom(BCRYPT_ALG_HANDLE hAlgorithm, PUCHAR pbBuffer, ULONG cbBuffer, ULONG dwFlags) {
    (void)hAlgorithm;
    (void)dwFlags;
    if (!pbBuffer || cbBuffer == 0) return 0;
    HCRYPTPROV prov = 0;
    if (!CryptAcquireContextW(&prov, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) return (int)0xC0000001u;
    const BOOL ok = CryptGenRandom(prov, cbBuffer, pbBuffer);
    CryptReleaseContext(prov, 0);
    return ok ? 0 : (int)0xC0000001u;
}
