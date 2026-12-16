#include "core/Paths.h"

#include <windows.h>
#include <shlobj.h>

namespace st::paths {

namespace fs = std::filesystem;

#ifdef ST_XP
static fs::path localAppDataFolder() {
    wchar_t raw[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, nullptr, 0, raw))) return raw;
    return {};
}
#else
static fs::path knownFolder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    fs::path result;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &raw))) result = raw;
    CoTaskMemFree(raw);
    return result;
}
#endif

static fs::path ensure(fs::path p) {
    std::error_code ec;
    fs::create_directories(p, ec);
    return p;
}

// SHADETUBE_DATA_DIR (dev / tests): use another profile folder instead of %LOCALAPPDATA%\ShadeTube, so a test run
// never touches the user's settings, library, session or caches.
const fs::path& appData() {
    static const fs::path dir = [] {
        wchar_t buf[MAX_PATH];
        const DWORD n = GetEnvironmentVariableW(L"SHADETUBE_DATA_DIR", buf, MAX_PATH);
        if (n > 0 && n < MAX_PATH) return ensure(fs::path(buf));
#ifdef ST_XP
        return ensure(localAppDataFolder() / L"ShadeTube");
#else
        return ensure(knownFolder(FOLDERID_LocalAppData) / L"ShadeTube");
#endif
    }();
    return dir;
}

fs::path logDir() { return ensure(appData() / L"logs"); }
fs::path cacheDir() { return ensure(appData() / L"cache"); }
fs::path imageCacheDir() { return ensure(cacheDir() / L"images"); }
fs::path downloadsDir() { return ensure(appData() / L"downloads"); }
fs::path settingsFile() { return appData() / L"settings.json"; }
fs::path runtimeDir() { return appData(); }

} // namespace st::paths
