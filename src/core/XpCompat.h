#pragma once
// Pre-included header for ST_XP (Windows XP SP2 target, _WIN32_WINNT=0x0501):
// declares Vista+ Win32 / Winsock symbols that are satisfied by xp_shims.c
// so shared Windows C++20 code builds cleanly without Vista+ OS dependencies.

#ifdef ST_XP
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <dwmapi.h>   // its DWMWA_* constants and prototypes, before the #defines below rename them

#ifdef __cplusplus
extern "C" {
#endif

ULONGLONG WINAPI xp_GetTickCount64(void);
int WINAPI xp_CompareStringOrdinal(LPCWSTR s1, int c1, LPCWSTR s2, int c2, BOOL ignoreCase);
HRESULT WINAPI xp_SetThreadDescription(HANDLE hThread, PCWSTR lpThreadDescription);
HRESULT WINAPI xp_GetThreadDescription(HANDLE hThread, PWSTR* ppszThreadDescription);
BOOL WINAPI xp_CancelIoEx(HANDLE hFile, LPOVERLAPPED lpOverlapped);

// ---- Vista+ user32 / dwmapi / shcore / powrprof, stubbed for XP (there is no DWM, no per-monitor DPI, no power
// notifications): a window is always at 96 DPI (or the system's single DPI setting) and its backdrop is opaque.
#ifndef HPOWERNOTIFY_DEFINED
typedef void* HPOWERNOTIFY;
#endif
/* ---- Vista+ NLS (xp_shims_nls.c): the Ex forms onto the LCID ones XP has ---- */
#ifndef LOCALE_NAME_USER_DEFAULT
#define LOCALE_NAME_USER_DEFAULT NULL
#endif
#ifndef LOCALE_NAME_INVARIANT
#define LOCALE_NAME_INVARIANT L""
#endif
#ifndef LOCALE_NAME_SYSTEM_DEFAULT
#define LOCALE_NAME_SYSTEM_DEFAULT L"!x-sys-default-locale"
#endif
#ifndef LINGUISTIC_IGNORECASE
#define LINGUISTIC_IGNORECASE 0x00000010
#endif
#ifndef LINGUISTIC_IGNOREDIACRITIC
#define LINGUISTIC_IGNOREDIACRITIC 0x00000020
#endif
#ifndef SORT_DIGITSASNUMBERS
#define SORT_DIGITSASNUMBERS 0x00000008
#endif
/* Vista+: the "day month" picture ("d MMMM"). XP has no LCTYPE for it, so xp_shims_nls.c answers it with the same
 * "d MMMM" that Windows itself reports for the languages the app ships (all day-first or Chinese). */
#ifndef LOCALE_SMONTHDAY
#define LOCALE_SMONTHDAY 0x00000078
#endif
/* Vista+: GetUserPreferredUILanguages() and its flag. XP has only GetUserDefaultUILanguage(). */
#ifndef MUI_LANGUAGE_NAME
#define MUI_LANGUAGE_NAME 0x8
#endif
/* Vista+: ReplaceFile() got this flag there. Its value is what the Vista+ SDK defines; XP's ReplaceFileW ignores
 * flags it does not know. */
#ifndef REPLACEFILE_IGNORE_ACL_ERRORS
#define REPLACEFILE_IGNORE_ACL_ERRORS 0x00000004
#endif
/* Windows 10 1803+: a waitable timer with 1 ms resolution. XP's CreateWaitableTimerExW fails on the flag, and the
 * callers fall back to Sleep() (src/ui/ScrollDemo.cpp). */
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
/* Vista+: CreateWaitableTimerExW (the plain CreateWaitableTimerW exists since NT 4, which is what the shim uses: the
 * flags are only a resolution hint). */
HANDLE WINAPI xp_CreateWaitableTimerExW(void* attributes, LPCWSTR name, DWORD flags, DWORD access);
int WINAPI xp_CompareStringEx(LPCWSTR locale, DWORD flags, LPCWCH s1, int c1, LPCWCH s2, int c2, void* version,
                              void* reserved, LPARAM param);
int WINAPI xp_LCMapStringEx(LPCWSTR locale, DWORD flags, LPCWCH src, int cchSrc, LPWSTR dst, int cchDst, void* version,
                            void* reserved, LPARAM param);
int WINAPI xp_GetLocaleInfoEx(LPCWSTR locale, LCTYPE type, LPWSTR buf, int cch);
int WINAPI xp_GetDateFormatEx(LPCWSTR locale, DWORD flags, const SYSTEMTIME* time, LPCWSTR format, LPWSTR buf, int cch,
                              LPCWSTR calendar);
int WINAPI xp_GetTimeFormatEx(LPCWSTR locale, DWORD flags, const SYSTEMTIME* time, LPCWSTR format, LPWSTR buf, int cch);
int WINAPI xp_GetNumberFormatEx(LPCWSTR locale, DWORD flags, LPCWSTR value, const void* format, LPWSTR buf, int cch);
BOOL WINAPI xp_GetUserPreferredUILanguages(DWORD flags, PULONG numLanguages, PWSTR languagesBuffer,
                                           PULONG bufferSize);

/* ---- Vista+ Unicode normalization (winnorm.h, xp_shims_norm.c): XP has no normalization forms ---- */
typedef enum _XP_NORM_FORM {
    NormalizationOther = 0,
    NormalizationC = 1,
    NormalizationD = 2,
    NormalizationKC = 5,
    NormalizationKD = 6
} NORM_FORM;
int WINAPI xp_NormalizeString(NORM_FORM form, LPCWSTR src, int cchSrc, LPWSTR dst, int cchDst);

UINT WINAPI xp_GetDpiForWindow(HWND hwnd);
int WINAPI xp_GetSystemMetricsForDpi(int index, UINT dpi);
HPOWERNOTIFY WINAPI xp_RegisterPowerSettingNotification(HANDLE hRecipient, LPCGUID PowerSettingGuid, DWORD Flags);
BOOL WINAPI xp_UnregisterPowerSettingNotification(HPOWERNOTIFY Handle);
HRESULT WINAPI xp_DwmSetWindowAttribute(HWND hwnd, DWORD attr, LPCVOID data, DWORD size);
HRESULT WINAPI xp_DwmGetWindowAttribute(HWND hwnd, DWORD attr, PVOID data, DWORD size);
HRESULT WINAPI xp_DwmExtendFrameIntoClientArea(HWND hwnd, const MARGINS* margins);
BOOL WINAPI xp_DwmDefWindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT* result);
HRESULT WINAPI xp_DwmGetCompositionTimingInfo(HWND hwnd, DWM_TIMING_INFO* info);
BOOL WINAPI xp_SetProcessDpiAwarenessContext(HANDLE context);
BOOL WINAPI xp_EnableNonClientDpiScaling(HWND hwnd);
BOOL WINAPI xp_AdjustWindowRectExForDpi(LPRECT rect, DWORD style, BOOL menu, DWORD exStyle, UINT dpi);
BOOL WINAPI xp_SetWindowDisplayAffinity(HWND hwnd, DWORD affinity);
BOOL WINAPI xp_GetPointerInfo(int id, void* info);
BOOL WINAPI xp_GetPointerType(int id, int* type);
BOOL WINAPI xp_GetPointerPenInfo(int id, void* info);

#ifndef POLLRDNORM
#define POLLRDNORM 0x0100
#define POLLWRNORM 0x0010
#define POLLERR    0x0001
#define POLLHUP    0x0002
typedef struct pollfd {
    SOCKET fd;
    SHORT events;
    SHORT revents;
} WSAPOLLFD, *PWSAPOLLFD, *LPWSAPOLLFD;
#endif

int WSAAPI xp_WSAPoll(void* fdArray, ULONG fds, INT timeout);
INT WSAAPI xp_inet_pton(INT family, PCSTR pszAddrString, PVOID pAddrBuf);
PCSTR WSAAPI xp_inet_ntop(INT family, const void* pAddr, PSTR pStringBuf, size_t StringBufSize);

#ifdef __cplusplus
}
#endif

#ifndef GetTickCount64
#define GetTickCount64 xp_GetTickCount64
#endif
#ifndef CompareStringOrdinal
#define CompareStringOrdinal xp_CompareStringOrdinal
#endif
#ifndef SetThreadDescription
#define SetThreadDescription xp_SetThreadDescription
#endif
#ifndef GetThreadDescription
#define GetThreadDescription xp_GetThreadDescription
#endif
#ifndef CancelIoEx
#define CancelIoEx xp_CancelIoEx
#endif
#ifndef WSAPoll
#define WSAPoll(a, b, c) xp_WSAPoll((a), (b), (c))
#endif
#ifndef inet_pton
#define inet_pton xp_inet_pton
#endif
#ifndef inet_ntop
#define inet_ntop xp_inet_ntop
#endif
/* InetPtonA/W only exist from Vista: ws2tcpip.h hides them at 0x0501, so the name is free to map onto the shim. */
#ifndef InetPtonA
#define InetPtonA xp_inet_pton
#endif


#ifndef CompareStringEx
#define CompareStringEx xp_CompareStringEx
#endif
#ifndef LCMapStringEx
#define LCMapStringEx xp_LCMapStringEx
#endif
#ifndef GetLocaleInfoEx
#define GetLocaleInfoEx xp_GetLocaleInfoEx
#endif
#ifndef GetDateFormatEx
#define GetDateFormatEx xp_GetDateFormatEx
#endif
#ifndef GetTimeFormatEx
#define GetTimeFormatEx xp_GetTimeFormatEx
#endif
#ifndef GetNumberFormatEx
#define GetNumberFormatEx xp_GetNumberFormatEx
#endif
#ifndef GetUserPreferredUILanguages
#define GetUserPreferredUILanguages xp_GetUserPreferredUILanguages
#endif
#ifndef NormalizeString
#define NormalizeString xp_NormalizeString
#endif
#ifndef CreateWaitableTimerExW
#define CreateWaitableTimerExW xp_CreateWaitableTimerExW
#endif
#ifndef RegGetValueW
#define RegGetValueW xp_RegGetValueW
#endif
#ifndef RegSetKeyValueW
#define RegSetKeyValueW xp_RegSetKeyValueW
#endif
#ifndef RegDeleteKeyValueW
#define RegDeleteKeyValueW xp_RegDeleteKeyValueW
#endif
#ifndef RegDeleteTreeW
#define RegDeleteTreeW xp_RegDeleteTreeW
#endif
#ifndef ChangeWindowMessageFilterEx
#define ChangeWindowMessageFilterEx xp_ChangeWindowMessageFilterEx
#endif
#ifndef QueryThreadCycleTime
#define QueryThreadCycleTime xp_QueryThreadCycleTime
#endif
#ifndef QueryFullProcessImageNameW
#define QueryFullProcessImageNameW xp_QueryFullProcessImageNameW
#endif
#ifndef GetDpiForSystem
#define GetDpiForSystem xp_GetDpiForSystem
#endif
#ifndef CancelSynchronousIo
#define CancelSynchronousIo xp_CancelSynchronousIo
#endif
#ifndef GetGeoInfoEx
#define GetGeoInfoEx xp_GetGeoInfoEx
#endif
#ifndef GetDynamicTimeZoneInformation
#define GetDynamicTimeZoneInformation xp_GetDynamicTimeZoneInformation
#endif
#ifndef EnumDynamicTimeZoneInformation
#define EnumDynamicTimeZoneInformation xp_EnumDynamicTimeZoneInformation
#endif
#ifndef SystemTimeToTzSpecificLocalTimeEx
#define SystemTimeToTzSpecificLocalTimeEx xp_SystemTimeToTzSpecificLocalTimeEx
#endif
#ifndef GetDpiForWindow
#define GetDpiForWindow xp_GetDpiForWindow
#endif
#ifndef GetSystemMetricsForDpi
#define GetSystemMetricsForDpi xp_GetSystemMetricsForDpi
#endif
#ifndef RegisterPowerSettingNotification
#define RegisterPowerSettingNotification xp_RegisterPowerSettingNotification
#endif
#ifndef UnregisterPowerSettingNotification
#define UnregisterPowerSettingNotification xp_UnregisterPowerSettingNotification
#endif
#ifndef DwmSetWindowAttribute
#define DwmSetWindowAttribute xp_DwmSetWindowAttribute
#endif
#ifndef DwmGetWindowAttribute
#define DwmGetWindowAttribute xp_DwmGetWindowAttribute
#endif
#ifndef DwmExtendFrameIntoClientArea
#define DwmExtendFrameIntoClientArea xp_DwmExtendFrameIntoClientArea
#endif
#ifndef DwmDefWindowProc
#define DwmDefWindowProc xp_DwmDefWindowProc
#endif
#ifndef DwmGetCompositionTimingInfo
#define DwmGetCompositionTimingInfo xp_DwmGetCompositionTimingInfo
#endif
#ifndef SetProcessDpiAwarenessContext
#define SetProcessDpiAwarenessContext xp_SetProcessDpiAwarenessContext
#endif
#ifndef EnableNonClientDpiScaling
#define EnableNonClientDpiScaling xp_EnableNonClientDpiScaling
#endif
#ifndef AdjustWindowRectExForDpi
#define AdjustWindowRectExForDpi xp_AdjustWindowRectExForDpi
#endif

// Window styles / events Windows 8 and later added (harmless values: ignored by XP's user32).
#ifndef WS_EX_NOREDIRECTIONBITMAP
#define WS_EX_NOREDIRECTIONBITMAP 0x00200000L
#endif
#ifndef EVENT_OBJECT_CLOAKED
#define EVENT_OBJECT_CLOAKED 0x8014
#endif
#ifndef EVENT_OBJECT_UNCLOAKED
#define EVENT_OBJECT_UNCLOAKED 0x8015
#endif
#if 0  /* dwmapi.h defines it */
#define DWMWA_CLOAKED 14
#endif
#if 0  /* dwmapi.h defines it */
#define DWMWA_EXTENDED_FRAME_BOUNDS 9
#endif
#if 0  /* dwmapi.h defines it */
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#if 0  /* dwmapi.h defines it */
#define DWMWA_BORDER_COLOR 34
#endif
#if 0  /* dwmapi.h defines it */
#define DWMWA_CAPTION_COLOR 35
#endif
#if 0  /* dwmapi.h defines it */
#define DWMWA_CAPTION_BUTTON_BOUNDS 5
#endif
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif
#ifndef WM_GETDPISCALEDSIZE
#define WM_GETDPISCALEDSIZE 0x02E4
#endif
#ifndef SPI_GETCLIENTAREAANIMATION
#define SPI_GETCLIENTAREAANIMATION 0x1042
#endif
#ifndef WM_MOUSEHWHEEL
#define WM_MOUSEHWHEEL 0x020E
#endif
#ifndef SM_CXPADDEDBORDER
#define SM_CXPADDEDBORDER 0
#endif
#ifndef PBT_POWERSETTINGCHANGE
#define PBT_POWERSETTINGCHANGE 0x8010
typedef struct XP_POWERBROADCAST_SETTING {
    GUID PowerSetting;
    DWORD DataLength;
    UCHAR Data[1];
} XP_POWERBROADCAST_SETTING, POWERBROADCAST_SETTING, *PPOWERBROADCAST_SETTING;
#endif

#ifndef THREAD_QUERY_LIMITED_INFORMATION
#define THREAD_QUERY_LIMITED_INFORMATION THREAD_QUERY_INFORMATION
#endif
/* Vista+: "query only the limited information" opens. XP knows only PROCESS_QUERY_INFORMATION, and its token lets a
 * user open their own process with it, so the wider right is a safe substitute. */
#ifndef PROCESS_QUERY_LIMITED_INFORMATION
#define PROCESS_QUERY_LIMITED_INFORMATION PROCESS_QUERY_INFORMATION
#endif
/* Vista+: the registry helpers that take a subkey and a value name in one call (xp_shims_reg.c, onto
 * RegOpenKeyExW/RegSetValueExW/RegDeleteValueW). */
#ifdef __cplusplus
extern "C" {
#endif
typedef LONG(WINAPI* xp_reg_proc_fn)(void);
LSTATUS WINAPI xp_RegGetValueW(HKEY key, LPCWSTR subKey, LPCWSTR value, DWORD flags, LPDWORD type, PVOID data,
                               LPDWORD cbData);
LSTATUS WINAPI xp_RegSetKeyValueW(HKEY key, LPCWSTR subKey, LPCWSTR value, DWORD type, LPCVOID data, DWORD cbData);
LSTATUS WINAPI xp_RegDeleteKeyValueW(HKEY key, LPCWSTR subKey, LPCWSTR value);
LSTATUS WINAPI xp_RegDeleteTreeW(HKEY key, LPCWSTR subKey);
/* Vista+: UIPI message filters and the per-process/thread cycle counter. XP has no UIPI, so every message already
 * reaches the window and the filter call is a no-op that reports success. */
BOOL WINAPI xp_ChangeWindowMessageFilterEx(HWND hwnd, UINT msg, DWORD action, void* changeInfo);
BOOL WINAPI xp_QueryThreadCycleTime(HANDLE thread, PULONGLONG cycles);
/* Vista+: QueryFullProcessImageNameW (xp_shims.c answers it through psapi's GetModuleFileNameExW). */
BOOL WINAPI xp_QueryFullProcessImageNameW(HANDLE process, DWORD flags, LPWSTR exeName, PDWORD size);
UINT WINAPI xp_GetDpiForSystem(void);
BOOL WINAPI xp_CancelSynchronousIo(HANDLE thread);
int WINAPI xp_GetGeoInfoEx(WCHAR* location, int geoType, WCHAR* geoData, int geoDataCount);
DWORD WINAPI xp_GetDynamicTimeZoneInformation(DYNAMIC_TIME_ZONE_INFORMATION* out);
DWORD WINAPI xp_EnumDynamicTimeZoneInformation(DWORD index, DYNAMIC_TIME_ZONE_INFORMATION* out);
BOOL WINAPI xp_SystemTimeToTzSpecificLocalTimeEx(const DYNAMIC_TIME_ZONE_INFORMATION* zone, const SYSTEMTIME* utc,
                                                SYSTEMTIME* local);
#ifdef __cplusplus
}
#endif
#ifndef MOD_NOREPEAT
#define MOD_NOREPEAT 0x4000   /* XP ignores the bit: auto-repeat filtering simply does not happen there */
#endif
#ifndef SPI_SETCLIENTAREAANIMATION
#define SPI_SETCLIENTAREAANIMATION 0x1043
#endif
#ifndef MSGFLT_ALLOW
#define MSGFLT_ALLOW 1
#define MSGFLT_DISALLOW 2
#define MSGFLT_RESET 0
#endif
#ifndef KF_FLAG_DONT_VERIFY
#define KF_FLAG_DONT_VERIFY 0x00004000   /* only passed to SHGetKnownFolderPath, which XP does not have */
#endif
#ifndef POLLNVAL
#define POLLNVAL 0x0020   /* XP's WinSock has no WSAPoll, and its poll() emulation has no POLLNVAL */
#endif
#ifndef NIF_SHOWTIP
#define NIF_SHOWTIP 0x00000080   /* tray: show the tooltip as a standard balloon */
#endif
#ifndef NIIF_RESPECT_QUIET_TIME
#define NIIF_RESPECT_QUIET_TIME 0x00000080
#endif
#ifndef NOTIFYICON_VERSION_4
#define NOTIFYICON_VERSION_4 4
#endif
/* Windows 10 1703+: a WIC cubic filter; XP's WIC has the plain cubic one, which is the closest it offers. */
#define WICBitmapInterpolationModeHighQualityCubic WICBitmapInterpolationModeCubic
#ifndef DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
#define DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 ((HANDLE)-4)
#endif
#ifndef HeapEnableTerminationOnCorruption
#define HeapEnableTerminationOnCorruption ((HEAP_INFORMATION_CLASS)1)
#endif

#endif // ST_XP
