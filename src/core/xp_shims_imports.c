/* XP (Windows XP SP2, 5.1) replacements for symbols that the MSVC/mingw runtime and precompiled libc++ import
 * from kernel32 / msvcrt but XP does not export. The callers in the final link refer to the IAT slots directly
 * (__imp__name), so each shim is paired with a pointer variable carrying that exact linker name. */
#define _WIN32_WINNT 0x0501
#define WINVER 0x0501
#include <windows.h>
#include <wchar.h>
#include <stdarg.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>

/* ---- msvcrt: swscanf_s (XP's msvcrt has only swscanf, and no vswscanf at all) ---- */
static int xp_parse_double(const wchar_t* s, const wchar_t** end, double* out) {
    const wchar_t* p = s;
    int neg = 0;
    if (*p == L'+' || *p == L'-') {
        neg = (*p == L'-');
        ++p;
    }
    int digits = 0;
    double val = 0.0;
    while (*p >= L'0' && *p <= L'9') {
        val = val * 10.0 + (double)(*p - L'0');
        ++p;
        ++digits;
    }
    if (*p == L'.') {
        ++p;
        double scale = 0.1;
        while (*p >= L'0' && *p <= L'9') {
            val += (double)(*p - L'0') * scale;
            scale *= 0.1;
            ++p;
            ++digits;
        }
    }
    if (!digits) return 0;
    if (*p == L'e' || *p == L'E') {
        const wchar_t* e = p + 1;
        int eneg = 0;
        if (*e == L'+' || *e == L'-') {
            eneg = (*e == L'-');
            ++e;
        }
        if (*e >= L'0' && *e <= L'9') {
            int exp = 0;
            while (*e >= L'0' && *e <= L'9') {
                if (exp < 1000) exp = exp * 10 + (int)(*e - L'0');
                ++e;
            }
            while (exp-- > 0) val = eneg ? val / 10.0 : val * 10.0;
            p = e;
        }
    }
    *out = neg ? -val : val;
    *end = p;
    return 1;
}

static int xp_parse_int(const wchar_t* s, const wchar_t** end, int base, long long* out) {
    const wchar_t* p = s;
    int neg = 0;
    if (*p == L'+' || *p == L'-') {
        neg = (*p == L'-');
        ++p;
    }
    if (base == 16 && p[0] == L'0' && (p[1] == L'x' || p[1] == L'X')) p += 2;
    unsigned long long val = 0;
    int digits = 0;
    for (;;) {
        wchar_t c = *p;
        int d;
        if (c >= L'0' && c <= L'9') d = c - L'0';
        else if (c >= L'a' && c <= L'f') d = c - L'a' + 10;
        else if (c >= L'A' && c <= L'F') d = c - L'A' + 10;
        else break;
        if (d >= base) break;
        val = val * (unsigned)base + (unsigned)d;
        ++p;
        ++digits;
    }
    if (!digits) return 0;
    *out = neg ? -(long long)val : (long long)val;
    *end = p;
    return 1;
}

int __cdecl xp_swscanf_s(const wchar_t* src, const wchar_t* fmt, ...) {
    if (!src || !fmt) return -1;
    va_list ap;
    va_start(ap, fmt);
    const wchar_t* s = src;
    const wchar_t* f = fmt;
    int assigned = 0;
    while (*f) {
        if (*f == L' ' || *f == L'\t' || *f == L'\n' || *f == L'\r' || *f == L'\f' || *f == L'\v') {
            while (*s == L' ' || *s == L'\t' || *s == L'\n' || *s == L'\r' || *s == L'\f' || *s == L'\v') ++s;
            ++f;
            continue;
        }
        if (*f != L'%') {
            if (*s != *f) break;
            ++s;
            ++f;
            continue;
        }
        ++f;
        if (*f == L'%') {
            if (*s != L'%') break;
            ++s;
            ++f;
            continue;
        }
        /* flags/width are accepted and ignored (the callers in the app use plain conversions) */
        while (*f == L'#' || *f == L'0' || *f == L'-' || *f == L'+' || *f == L' ') ++f;
        while (*f >= L'0' && *f <= L'9') ++f;
        int longs = 0;
        int half = 0;
        int isLongDouble = 0;
        for (;;) {
            if (*f == L'l') {
                ++longs;
                ++f;
            } else if (*f == L'h') {
                ++half;
                ++f;
            } else if (*f == L'L') {
                isLongDouble = 1;
                ++f;
            } else {
                break;
            }
        }
        while (*s == L' ' || *s == L'\t' || *s == L'\n' || *s == L'\r' || *s == L'\f' || *s == L'\v') ++s;
        const wchar_t conv = *f;
        if (!conv) break;
        if (conv == L'f' || conv == L'e' || conv == L'g' || conv == L'E' || conv == L'G') {
            const wchar_t* e = s;
            double v = 0;
            if (!xp_parse_double(s, &e, &v) || e == s) break;
            s = e;
            if (longs || isLongDouble) *va_arg(ap, double*) = v;
            else *va_arg(ap, float*) = (float)v;
            ++assigned;
            ++f;
        } else if (conv == L'd' || conv == L'i' || conv == L'u' || conv == L'x' || conv == L'X' || conv == L'o') {
            const wchar_t* e = s;
            long long v = 0;
            int base = (conv == L'x' || conv == L'X') ? 16 : (conv == L'o' ? 8 : 10);
            if (!xp_parse_int(s, &e, base, &v) || e == s) break;
            s = e;
            if (longs >= 2) *va_arg(ap, long long*) = conv == L'u' ? (long long)(unsigned long long)v : v;
            else if (longs == 1) *va_arg(ap, long*) = (long)v;
            else if (half) *va_arg(ap, short*) = (short)v;
            else *va_arg(ap, int*) = (int)v;
            ++assigned;
            ++f;
        } else if (conv == L's') {
            if (!*s) break;
            wchar_t* out = va_arg(ap, wchar_t*);
            while (*s && !(*s == L' ' || *s == L'\t' || *s == L'\n' || *s == L'\r' || *s == L'\f' || *s == L'\v'))
                *out++ = *s++;
            *out = L'\0';
            ++assigned;
            ++f;
        } else if (conv == L'c') {
            if (!*s) break;
            *va_arg(ap, wchar_t*) = *s++;
            ++assigned;
            ++f;
        } else {
            break;
        }
    }
    va_end(ap);
    return assigned;
}

/* ---- msvcrt: wcscpy_s / wcsncpy_s (Annex K) ---- */
static int __cdecl xp_wcscpy_s_impl(wchar_t* dst, size_t dstSize, const wchar_t* src) {
    if (!dst || dstSize == 0) return EINVAL;
    if (!src) {
        dst[0] = L'\0';
        return EINVAL;
    }
    const size_t len = wcslen(src);
    if (len >= dstSize) {
        dst[0] = L'\0';
        return ERANGE;
    }
    memcpy(dst, src, (len + 1) * sizeof(wchar_t));
    return 0;
}

static int __cdecl xp_wcsncpy_s_impl(wchar_t* dst, size_t dstSize, const wchar_t* src, size_t count) {
    if (!dst || dstSize == 0) return EINVAL;
    if (!src) {
        dst[0] = L'\0';
        return EINVAL;
    }
    if (count == (size_t)-1) { /* _TRUNCATE */
        const size_t len = wcslen(src);
        const size_t n = len < dstSize - 1 ? len : dstSize - 1;
        memcpy(dst, src, n * sizeof(wchar_t));
        dst[n] = L'\0';
        return 0;
    }
    const size_t len = wcslen(src);
    if (len >= dstSize) {
        dst[0] = L'\0';
        return ERANGE;
    }
    size_t n = len < count ? len : count;
    memcpy(dst, src, n * sizeof(wchar_t));
    dst[n] = L'\0';
    return 0;
}

/* ---- kernel32: GetFileInformationByHandleEx / SetFileInformationByHandle via ntdll (present on XP) ---- */
typedef LONG XP_NTSTATUS;
typedef struct {
    union {
        XP_NTSTATUS Status;
        void* Pointer;
    };
    ULONG_PTR Information;
} XP_IO_STATUS_BLOCK;

typedef XP_NTSTATUS(NTAPI* XP_NtQueryInformationFileFn)(HANDLE, XP_IO_STATUS_BLOCK*, void*, ULONG, ULONG);
typedef XP_NTSTATUS(NTAPI* XP_NtSetInformationFileFn)(HANDLE, XP_IO_STATUS_BLOCK*, void*, ULONG, ULONG);
typedef ULONG(NTAPI* XP_RtlNtStatusToDosErrorFn)(XP_NTSTATUS);

static void* xp_ntdll_proc(const char* name) {
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    if (!nt) return NULL;
    return (void*)GetProcAddress(nt, name);
}

static void xp_set_nt_error(XP_NTSTATUS status) {
    XP_RtlNtStatusToDosErrorFn conv = (XP_RtlNtStatusToDosErrorFn)xp_ntdll_proc("RtlNtStatusToDosError");
    SetLastError(conv ? conv(status) : ERROR_GEN_FAILURE);
}

BOOL WINAPI xp_GetFileInformationByHandleEx_impl(HANDLE hFile, int infoClass, LPVOID buf, DWORD size) {
    ULONG ntClass;
    switch (infoClass) {
        case 0: ntClass = 4; break;  /* FileBasicInfo -> FileBasicInformation */
        case 1: ntClass = 5; break;  /* FileStandardInfo -> FileStandardInformation */
        case 2: ntClass = 9; break;  /* FileNameInfo -> FileNameInformation */
        case 9: ntClass = 35; break; /* FileAttributeTagInfo -> FileAttributeTagInformation */
        default:
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
    }
    XP_NtQueryInformationFileFn query = (XP_NtQueryInformationFileFn)xp_ntdll_proc("NtQueryInformationFile");
    if (!query) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }
    XP_IO_STATUS_BLOCK iosb;
    iosb.Status = 0;
    iosb.Information = 0;
    const XP_NTSTATUS st = query(hFile, &iosb, buf, size, ntClass);
    if (st < 0) {
        xp_set_nt_error(st);
        return FALSE;
    }
    return TRUE;
}

BOOL WINAPI xp_SetFileInformationByHandle_impl(HANDLE hFile, int infoClass, LPVOID buf, DWORD size) {
    ULONG ntClass;
    switch (infoClass) {
        case 0: ntClass = 4; break;  /* FileBasicInfo -> FileBasicInformation */
        case 4: ntClass = 13; break; /* FileDispositionInfo -> FileDispositionInformation */
        case 5: ntClass = 19; break; /* FileAllocationInfo -> FileAllocationInformation */
        case 6: ntClass = 20; break; /* FileEndOfFileInfo -> FileEndOfFileInformation */
        default:
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
    }
    XP_NtSetInformationFileFn set = (XP_NtSetInformationFileFn)xp_ntdll_proc("NtSetInformationFile");
    if (!set) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }
    XP_IO_STATUS_BLOCK iosb;
    iosb.Status = 0;
    iosb.Information = 0;
    const XP_NTSTATUS st = set(hFile, &iosb, buf, size, ntClass);
    if (st < 0) {
        xp_set_nt_error(st);
        return FALSE;
    }
    return TRUE;
}

/* ---- kernel32 / winnls: GetUserDefaultGeoName (Vista+); answer with the ISO-2 country code ---- */
int WINAPI xp_GetUserDefaultGeoName_impl(LPWSTR geoName, int geoNameCount) {
    if (!geoName || geoNameCount <= 0) return 0;
    const GEOID id = GetUserGeoID(GEOCLASS_NATION);
    if (id != GEOID_NOT_AVAILABLE) {
        const int n = GetGeoInfoW(id, GEO_ISO2, geoName, geoNameCount, 0);
        if (n > 0) return n;
    }
    wchar_t tmp[8];
    const int n = GetLocaleInfoW(GetUserDefaultLCID(), LOCALE_SISO3166CTRYNAME, tmp, 8);
    if (n > 0 && n <= geoNameCount) {
        memcpy(geoName, tmp, (size_t)n * sizeof(wchar_t));
        return n;
    }
    return 0;
}

/* ---- IAT slot pointers with the exact names the callers import ---- */
typedef int(__cdecl* xp_swscanf_s_fn)(const wchar_t*, const wchar_t*, ...);
int (__cdecl* xp_imp_swscanf_s)(const wchar_t*, const wchar_t*, ...) __asm__("__imp__swscanf_s") = xp_swscanf_s;

typedef int(__cdecl* xp_wcscpy_s_fn)(wchar_t*, size_t, const wchar_t*);
int (__cdecl* xp_imp_wcscpy_s)(wchar_t*, size_t, const wchar_t*) __asm__("__imp__wcscpy_s") = xp_wcscpy_s_impl;

typedef int(__cdecl* xp_wcsncpy_s_fn)(wchar_t*, size_t, const wchar_t*, size_t);
int (__cdecl* xp_imp_wcsncpy_s)(wchar_t*, size_t, const wchar_t*, size_t) __asm__("__imp__wcsncpy_s") =
    xp_wcsncpy_s_impl;

typedef BOOL(WINAPI* xp_gfihbe_fn)(HANDLE, int, LPVOID, DWORD);
BOOL(WINAPI* xp_imp_GetFileInformationByHandleEx)(HANDLE, int, LPVOID, DWORD)
    __asm__("__imp__GetFileInformationByHandleEx@16") = xp_GetFileInformationByHandleEx_impl;

typedef BOOL(WINAPI* xp_sfihb_fn)(HANDLE, int, LPVOID, DWORD);
BOOL(WINAPI* xp_imp_SetFileInformationByHandle)(HANDLE, int, LPVOID, DWORD)
    __asm__("__imp__SetFileInformationByHandle@16") = xp_SetFileInformationByHandle_impl;

typedef int(WINAPI* xp_gudgn_fn)(LPWSTR, int);
int(WINAPI* xp_imp_GetUserDefaultGeoName)(LPWSTR, int) __asm__("__imp__GetUserDefaultGeoName@8") =
    xp_GetUserDefaultGeoName_impl;
