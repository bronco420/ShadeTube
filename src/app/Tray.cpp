#include "app/Tray.h"

#include "app/WinShell.h"
#include "core/I18n.h"
#include "core/Log.h"
#include "core/Settings.h"

#include <shellapi.h>
#include <windowsx.h>

#include <exception>
#include <utility>

namespace st::app {

namespace {
constexpr wchar_t kClassName[] = L"ShadeTube.Tray";
constexpr UINT kCallback = WM_APP + 0x54;   // Shell_NotifyIcon callback message
constexpr UINT kIconId = 1;
enum : UINT { kCmdPlay = 1, kCmdNext, kCmdPrev, kCmdShow, kCmdQuit, kCmdPrivate, kCmdSupport };

// Windows XP's shell only knows NOTIFYICONDATA up to V2 (V3 added guidItem, V4 hBalloonIcon); handing it the newer,
// larger struct makes NIM_ADD fail. XP also has no NIF_SHOWTIP and no NIM_SETVERSION/NIN_SELECT, so the classic
// WM_LBUTTONUP / WM_RBUTTONUP callbacks are the ones that arrive there.
#ifdef ST_XP
constexpr UINT kShowTip = 0;
#else
constexpr UINT kShowTip = NIF_SHOWTIP;
#endif

void initNid(NOTIFYICONDATAW& nid) {
    ZeroMemory(&nid, sizeof nid);
#ifdef ST_XP
    nid.cbSize = NOTIFYICONDATAW_V2_SIZE;
#else
    nid.cbSize = sizeof nid;
#endif
}

#ifdef ST_XP
// Windows XP's NOTIFYICONDATAW is the older layout: szTip[64] and szInfo at offset 160 (the modern headers put
// szTip[128] there and szInfo at 288), and its shell only accepts the sizes it knows. NidXp mirrors the XP struct
// exactly and is what every Shell_NotifyIcon call gets on XP.
struct NidXp {
    DWORD cbSize;
    HWND hWnd;
    UINT uID;
    UINT uFlags;
    UINT uCallbackMessage;
    HICON hIcon;
    WCHAR szTip[64];
    DWORD dwState;
    DWORD dwStateMask;
    WCHAR szInfo[256];
    UINT uTimeout;
    WCHAR szInfoTitle[64];
    DWORD dwInfoFlags;
};
static_assert(sizeof(NidXp) == 808, "Windows XP NOTIFYICONDATAW is 808 bytes on 32-bit");

// Copies the modern struct into XP's layout. If the shell still refuses NIM_ADD (it answers FALSE without an error
// when it does not like cbSize), retries with the 1995 V1 size, which every shell accepts.
BOOL shellNotify(DWORD action, const NOTIFYICONDATAW& n) {
    NidXp x{};
    x.cbSize = sizeof x;
    x.hWnd = n.hWnd;
    x.uID = n.uID;
    x.uFlags = n.uFlags;
    x.uCallbackMessage = n.uCallbackMessage;
    x.hIcon = n.hIcon;
    lstrcpynW(x.szTip, n.szTip, 64);
    x.dwState = n.dwState;
    x.dwStateMask = n.dwStateMask;
    lstrcpynW(x.szInfo, n.szInfo, 256);
    x.uTimeout = 10000;   // XP only; ignored after it
    lstrcpynW(x.szInfoTitle, n.szInfoTitle, 64);
    x.dwInfoFlags = n.dwInfoFlags & (NIIF_ERROR | NIIF_INFO | NIIF_WARNING | NIIF_USER);
    if (Shell_NotifyIconW(action, reinterpret_cast<NOTIFYICONDATAW*>(&x))) return TRUE;
    if (action != NIM_ADD) return FALSE;
    x.cbSize = static_cast<DWORD>(offsetof(NidXp, dwState));   // V1: hWnd, uID, uFlags, callback, hIcon, szTip
    return Shell_NotifyIconW(action, reinterpret_cast<NOTIFYICONDATAW*>(&x));
}
#else
BOOL shellNotify(DWORD action, const NOTIFYICONDATAW& n) { return Shell_NotifyIconW(action, &n); }
#endif

// Native popup menus follow the app's dark theme (uxtheme ordinals 135/136: SetPreferredAppMode / FlushMenuThemes,
// Windows 10 1903+; on 1809 ordinal 135 is AllowDarkModeForApp(BOOL), which the same call enables). Undocumented
// but stable and widely used; silently skipped when unavailable.
void applyMenuTheme(bool dark) {
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using FlushMenuThemesFn = void(WINAPI*)();
    auto setMode = reinterpret_cast<SetPreferredAppModeFn>(reinterpret_cast<void*>(GetProcAddress(ux, MAKEINTRESOURCEA(135))));
    auto flush = reinterpret_cast<FlushMenuThemesFn>(reinterpret_cast<void*>(GetProcAddress(ux, MAKEINTRESOURCEA(136))));
    if (setMode) setMode(dark ? 2 /*ForceDark*/ : 3 /*ForceLight*/);
    if (flush) flush();
    // uxtheme stays loaded for the process lifetime (it is already mapped by user32 anyway).
}
} // namespace

Tray::Tray(bool darkMenus) : accent_(winshell::kLogoAccent) {
    applyMenuTheme(darkMenus);
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
        registered = true;
        WNDCLASSEXW wc{sizeof wc};
        wc.lpfnWndProc = &Tray::wndProc;
        wc.hInstance = inst;
        wc.lpszClassName = kClassName;
        RegisterClassExW(&wc);
    }
    // Hidden top-level window (never shown). WS_EX_TOOLWINDOW keeps it out of Alt+Tab even if something shows it.
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, kClassName, L"ShadeTube.Tray", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, this);
    if (!hwnd_) {
        ST_LOG_ERROR("tray", "tray window creation failed (error {})", GetLastError());
        return;
    }
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    // An elevated instance would otherwise never see Explorer's broadcast.
    ChangeWindowMessageFilterEx(hwnd_, taskbarCreated_, MSGFLT_ALLOW, nullptr);
    tip_ = L"ShadeTube";
    mono_ = Settings::get().trayIconMono;
    loadIcon();
    add();   // may fail while Explorer is still starting (autostart): TaskbarCreated retries
}

Tray::~Tray() {
    if (hwnd_) {
        if (added_) {
            NOTIFYICONDATAW nid; initNid(nid);
            nid.hWnd = hwnd_;
            nid.uID = kIconId;
            shellNotify(NIM_DELETE, nid);
        }
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        DestroyWindow(hwnd_);
    }
    if (icon_) DestroyIcon(icon_);
}

void Tray::loadIcon() {
    const UINT dpi = hwnd_ ? GetDpiForWindow(hwnd_) : 96;
    const int px = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
    // One color like Windows' own icons, or the app icon in the accent at the small-icon size (the exe's own icon for
    // the logo's color).
    monoLight_ = winshell::systemUsesLightTheme();
    HICON icon = mono_ ? winshell::trayMarkIcon(px, winshell::glyphColor(monoLight_)) : nullptr;
    if (!icon) icon = winshell::appIcon(px, accent_);
    if (!icon) icon = static_cast<HICON>(CopyIcon(LoadIconW(nullptr, IDI_APPLICATION)));
    // The shell keeps its own copy of what NIM_ADD / NIM_MODIFY handed it: the old icon can go once replaced.
    if (icon_) DestroyIcon(icon_);
    icon_ = icon;
}

void Tray::setAccent(uint32_t rgb) {
    rgb &= 0xFFFFFF;
    if (rgb == accent_) return;
    accent_ = rgb;
    if (!mono_) refreshIcon();   // the one-color icon has no accent
}

void Tray::setMono(bool on) {
    if (on == mono_) return;
    mono_ = on;
    refreshIcon();
}

void Tray::refreshIcon() {
    const HICON old = std::exchange(icon_, nullptr);
    loadIcon();
    if (added_) {
        NOTIFYICONDATAW nid; initNid(nid);
        nid.hWnd = hwnd_;
        nid.uID = kIconId;
        nid.uFlags = NIF_ICON | kShowTip;   // NIF_SHOWTIP (Vista+) keeps the standard tooltip in balloons
        nid.hIcon = icon_;
        if (!shellNotify(NIM_MODIFY, nid)) ST_LOG_WARN("tray", "icon update failed");
    }
    if (old) DestroyIcon(old);
}

bool Tray::add() {
    if (!hwnd_) return false;
    NOTIFYICONDATAW nid; initNid(nid);
    nid.hWnd = hwnd_;
    nid.uID = kIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | kShowTip;
    nid.uCallbackMessage = kCallback;
    nid.hIcon = icon_;
    wcsncpy_s(nid.szTip, tip_.c_str(), _TRUNCATE);
    added_ = shellNotify(NIM_ADD, nid) != FALSE;
    if (!added_) {
        // TaskbarCreated is also broadcast on taskbar DPI changes while our icon still exists: replace it.
        NOTIFYICONDATAW del; initNid(del);
        del.hWnd = hwnd_;
        del.uID = kIconId;
        if (shellNotify(NIM_DELETE, del)) added_ = shellNotify(NIM_ADD, nid) != FALSE;
    }
    if (!added_) {
        ST_LOG_WARN("tray", "Shell_NotifyIcon(NIM_ADD) failed (error {}); waiting for TaskbarCreated", GetLastError());
        return false;
    }
#ifndef ST_XP
    nid.uVersion = NOTIFYICON_VERSION_4;   // NIN_SELECT / WM_CONTEXTMENU with anchor coordinates
    if (!Shell_NotifyIconW(NIM_SETVERSION, &nid)) ST_LOG_WARN("tray", "NIM_SETVERSION failed");
#endif
    ST_LOG_INFO("tray", "Shell_NotifyIcon(NIM_ADD) ok");
    return true;
}

void Tray::setTooltip(const std::wstring& tip) {
    std::wstring t = tip.size() > 127 ? tip.substr(0, 126) + L"…" : tip;
    if (t == tip_) return;
    tip_ = std::move(t);
    if (!added_) return;
    NOTIFYICONDATAW nid; initNid(nid);
    nid.hWnd = hwnd_;
    nid.uID = kIconId;
    nid.uFlags = NIF_TIP | kShowTip;
    wcsncpy_s(nid.szTip, tip_.c_str(), _TRUNCATE);
    shellNotify(NIM_MODIFY, nid);
}

void Tray::setDarkMenus(bool dark) { applyMenuTheme(dark); }

void Tray::balloon(const std::wstring& title, const std::wstring& text, bool error) {
    if (!added_) return;
    NOTIFYICONDATAW nid; initNid(nid);
    nid.hWnd = hwnd_;
    nid.uID = kIconId;
    // NIF_SHOWTIP is re-evaluated on every NIM_MODIFY with NOTIFYICON_VERSION_4: leaving it out would suppress
    // the standard tooltip from then on.
    nid.uFlags = NIF_INFO | kShowTip;
    wcsncpy_s(nid.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, text.c_str(), _TRUNCATE);
    nid.dwInfoFlags = (error ? NIIF_ERROR : NIIF_INFO) | NIIF_RESPECT_QUIET_TIME;
    if (!shellNotify(NIM_MODIFY, nid)) ST_LOG_WARN("tray", "balloon failed");
}

void Tray::run(const std::function<void()>& fn) const {
    if (!fn) return;
    try {
        fn();
    } catch (const std::exception& e) {
        ST_LOG_ERROR("tray", "handler threw: {}", e.what());
    } catch (...) {
        ST_LOG_ERROR("tray", "handler threw");
    }
}

void Tray::showMenu(POINT anchor) {
    MenuState st;
    run([&] {
        if (menuState) st = menuState();
    });
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    const UINT transport = MF_STRING | (st.hasTrack ? MF_ENABLED : MF_GRAYED);
    AppendMenuW(menu, transport, kCmdPlay, st.playing ? tr(L"Duraklat") : tr(L"Oynat"));
    AppendMenuW(menu, transport, kCmdNext, tr(L"Sonraki"));
    AppendMenuW(menu, transport, kCmdPrev, tr(L"Önceki"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (st.privateSession ? MF_CHECKED : MF_UNCHECKED), kCmdPrivate, tr(L"Gizli oturum"));
    AppendMenuW(menu, MF_STRING, kCmdSupport, tr(L"ShadeTube'a destek ol"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdShow, tr(L"ShadeTube'u göster"));
    AppendMenuW(menu, MF_STRING, kCmdQuit, tr(L"Çıkış"));
    SetMenuDefaultItem(menu, kCmdShow, FALSE);
    // The owner must be foreground or the menu won't close when the user clicks elsewhere (KB135788), and the
    // WM_NULL afterwards lets the next click on the icon open it again.
    SetForegroundWindow(hwnd_);
    UINT flags = TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN;
    flags |= GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
    const UINT cmd = static_cast<UINT>(TrackPopupMenuEx(menu, flags, anchor.x, anchor.y, hwnd_, nullptr));
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);
    Command c{};
    switch (cmd) {
    case kCmdPlay: c = Command::TogglePlay; break;
    case kCmdNext: c = Command::Next; break;
    case kCmdPrev: c = Command::Previous; break;
    case kCmdShow: c = Command::Show; break;
    case kCmdQuit: c = Command::Quit; break;
    case kCmdPrivate: c = Command::PrivateSession; break;
    case kCmdSupport: c = Command::Support; break;
    default: return;   // dismissed
    }
    run([&] {
        if (onCommand) onCommand(c);
    });
}

LRESULT Tray::handle(UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == kCallback) {
#ifdef ST_XP
        // Classic notification protocol: the mouse message is in lParam, the cursor position is not passed.
        switch (LOWORD(lp)) {
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK: run(onActivate); break;
        case WM_RBUTTONUP: {
            POINT pt;
            GetCursorPos(&pt);
            showMenu(pt);
            break;
        }
        default: break;
        }
#else
        switch (LOWORD(lp)) {
        case NIN_SELECT:
        case NIN_KEYSELECT: run(onActivate); break;
        case WM_CONTEXTMENU: {
            POINT pt{GET_X_LPARAM(wp), GET_Y_LPARAM(wp)};
            if (pt.x == 0 && pt.y == 0) GetCursorPos(&pt);
            showMenu(pt);
            break;
        }
        default: break;
        }
#endif
        return 0;
    }
    if (msg == WM_SETTINGCHANGE && mono_ && lp &&
        std::wstring_view(reinterpret_cast<const wchar_t*>(lp)) == L"ImmersiveColorSet" &&
        winshell::systemUsesLightTheme() != monoLight_) {
        refreshIcon();   // Windows' mode changed: white on a dark taskbar, dark on a light one
        return 0;
    }
    if (taskbarCreated_ && msg == taskbarCreated_) {
        // Explorer (re)started: every icon is gone. The DPI may have changed with it.
        ST_LOG_INFO("tray", "TaskbarCreated: re-adding the icon");
        added_ = false;
        loadIcon();
        add();
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

LRESULT CALLBACK Tray::wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    }
    auto* self = reinterpret_cast<Tray*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && self->hwnd_ == hwnd) return self->handle(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace st::app
