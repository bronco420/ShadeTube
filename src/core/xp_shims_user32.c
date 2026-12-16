/* Vista+ user32 / dwmapi / powrprof / shcore, stubbed for Windows XP: there is no DWM (no Mica, no rounded corners,
 * no cloaking), no per-monitor DPI, no power-setting notifications and no pointer API. A window is at the system's one
 * DPI setting and its backdrop is opaque. Declared in XpCompat.h, which also #defines the Vista+ names onto these. */
#define _WIN32_WINNT 0x0501
#define WINVER 0x0501
#include <windows.h>
#include <dwmapi.h>

#ifndef HPOWERNOTIFY_DEFINED
typedef void* HPOWERNOTIFY;
#endif

UINT WINAPI xp_GetDpiForWindow(HWND hwnd) {
    HDC dc = hwnd ? GetDC(hwnd) : GetDC(NULL);
    if (!dc) return 96;
    const int dpi = GetDeviceCaps(dc, LOGPIXELSX);
    if (hwnd)
        ReleaseDC(hwnd, dc);
    else
        ReleaseDC(NULL, dc);
    return dpi > 0 ? (UINT)dpi : 96;
}

int WINAPI xp_GetSystemMetricsForDpi(int index, UINT dpi) {
    const int base = GetSystemMetrics(index);
    if (dpi == 0 || dpi == 96) return base;
    return MulDiv(base, (int)dpi, 96);
}

HPOWERNOTIFY WINAPI xp_RegisterPowerSettingNotification(HANDLE hRecipient, LPCGUID PowerSettingGuid, DWORD Flags) {
    (void)hRecipient;
    (void)PowerSettingGuid;
    (void)Flags;
    return NULL;
}

BOOL WINAPI xp_UnregisterPowerSettingNotification(HPOWERNOTIFY Handle) {
    (void)Handle;
    return TRUE;
}

HRESULT WINAPI xp_DwmSetWindowAttribute(HWND hwnd, DWORD attr, LPCVOID data, DWORD size) {
    (void)hwnd;
    (void)attr;
    (void)data;
    (void)size;
    return (HRESULT)0x80004001L; /* E_NOTIMPL: no DWM, so every effect that asks "did it take?" sees it did not */
}

HRESULT WINAPI xp_DwmGetWindowAttribute(HWND hwnd, DWORD attr, PVOID data, DWORD size) {
    (void)hwnd;
    (void)attr;
    (void)data;
    (void)size;
    return (HRESULT)0x80004001L;
}

HRESULT WINAPI xp_DwmExtendFrameIntoClientArea(HWND hwnd, const MARGINS* margins) {
    (void)hwnd;
    (void)margins;
    return (HRESULT)0x80004001L;
}

BOOL WINAPI xp_DwmDefWindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT* result) {
    (void)hwnd;
    (void)msg;
    (void)wp;
    (void)lp;
    (void)result;
    return FALSE;
}

HRESULT WINAPI xp_DwmGetCompositionTimingInfo(HWND hwnd, DWM_TIMING_INFO* info) {
    (void)hwnd;
    (void)info;
    return (HRESULT)0x80004001L;
}

BOOL WINAPI xp_SetProcessDpiAwarenessContext(HANDLE context) {
    (void)context;
    return FALSE;
}

BOOL WINAPI xp_EnableNonClientDpiScaling(HWND hwnd) {
    (void)hwnd;
    return FALSE;
}

BOOL WINAPI xp_AdjustWindowRectExForDpi(LPRECT rect, DWORD style, BOOL menu, DWORD exStyle, UINT dpi) {
    (void)dpi;
    return AdjustWindowRectEx(rect, style, menu, exStyle);
}

BOOL WINAPI xp_SetWindowDisplayAffinity(HWND hwnd, DWORD affinity) {
    (void)hwnd;
    (void)affinity;
    return FALSE;
}

BOOL WINAPI xp_GetPointerType(int id, int* type) {
    (void)id;
    (void)type;
    return FALSE;
}

BOOL WINAPI xp_GetPointerInfo(int id, void* info) {
    (void)id;
    (void)info;
    return FALSE;
}

BOOL WINAPI xp_GetPointerPenInfo(int id, void* info) {
    (void)id;
    (void)info;
    return FALSE;
}

/* Vista+: the Ex form of CreateWaitableTimer. XP's CreateWaitableTimerW takes no flags (create it signalled or not,
 * with the default security), which is all the callers ask for. */
HANDLE WINAPI xp_CreateWaitableTimerExW(void* attributes, LPCWSTR name, DWORD flags, DWORD access) {
    (void)attributes;
    (void)flags;
    (void)access;
    return CreateWaitableTimerW(NULL, FALSE, name);
}
