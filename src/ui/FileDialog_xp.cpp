// ui::filedialog on Windows XP: the Win32 common dialogs (GetOpenFileNameW / GetSaveFileNameW / SHBrowseForFolderW),
// because IFileOpenDialog is Vista+ and there is no portal to ask. Same contract as FileDialog_gtk.cpp: modal over the
// window, the call returns when the user has chosen or cancelled, never throws. UI thread.
#if defined(_WIN32) && defined(ST_XP)
#include "ui/FileDialog.h"

#include "ui/Window.h"

#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>

namespace st::ui::filedialog {

namespace {

namespace fs = std::filesystem;

// "Ad\0*.png\0All\0*.*\0\0": the double-null-terminated pair list both dialogs want (a std::wstring keeps the embedded
// nulls; c_str() then ends with the second one).
std::wstring filterString(const std::vector<Filter>& filters) {
    std::wstring out;
    for (const auto& f : filters) {
        std::wstring patterns;
        for (const auto& p : f.patterns) {
            if (!patterns.empty()) patterns += L';';
            patterns += p;
        }
        out += f.name;
        out.push_back(L'\0');
        out += patterns;
        out.push_back(L'\0');
    }
    if (!filters.empty()) out.push_back(L'\0');
    return out;
}

HWND ownerOf(Window* owner) { return owner ? owner->hwnd() : nullptr; }

} // namespace

std::vector<fs::path> open(Window* owner, const Options& options, bool multiple) {
    std::vector<fs::path> out;
    // Room for the folder plus up to ~60 names, as the multi-select format needs them all in one buffer.
    std::vector<wchar_t> buffer(64 * 1024, L'\0');
    const std::wstring filter = filterString(options.filters);
    const std::wstring title = options.title;

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = ownerOf(owner);
    ofn.lpstrFilter = filter.empty() ? nullptr : filter.c_str();
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = buffer.data();
    ofn.nMaxFile = static_cast<DWORD>(buffer.size());
    ofn.lpstrTitle = title.empty() ? nullptr : title.c_str();
    ofn.lpstrInitialDir = options.folder.empty() ? nullptr : options.folder.c_str();
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (multiple) ofn.Flags |= OFN_ALLOWMULTISELECT;
    if (!GetOpenFileNameW(&ofn)) return out;

    const fs::path first = buffer.data();
    const wchar_t* next = buffer.data() + first.native().size() + 1;
    if (!multiple || *next == L'\0') {   // one file: the buffer holds the full path
        out.push_back(first);
        return out;
    }
    // Several: the folder first, then the names.
    for (; *next != L'\0'; next += wcslen(next) + 1) out.push_back(first / next);
    return out;
}

fs::path save(Window* owner, const Options& options) {
    std::vector<wchar_t> buffer(MAX_PATH * 4, L'\0');
    const std::wstring name = options.fileName;
    if (!name.empty()) wcsncpy(buffer.data(), name.c_str(), buffer.size() - 1);

    const std::wstring filter = filterString(options.filters);
    const std::wstring title = options.title;
    const std::wstring ext = options.defaultExtension;

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = ownerOf(owner);
    ofn.lpstrFilter = filter.empty() ? nullptr : filter.c_str();
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = buffer.data();
    ofn.nMaxFile = static_cast<DWORD>(buffer.size());
    ofn.lpstrTitle = title.empty() ? nullptr : title.c_str();
    ofn.lpstrInitialDir = options.folder.empty() ? nullptr : options.folder.c_str();
    ofn.lpstrDefExt = ext.empty() ? nullptr : ext.c_str();
    ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return {};
    return fs::path(buffer.data());
}

fs::path folder(Window* owner, const Options& options) {
    // SHBrowseForFolder takes a title but no "start in" folder (that needs its callback): the dialog opens where the
    // user last went, which is what XP's own folder pickers do too.
    wchar_t name[MAX_PATH]{};
    const std::wstring title = options.title;
    BROWSEINFOW bi{};
    bi.hwndOwner = ownerOf(owner);
    bi.pszDisplayName = name;
    bi.lpszTitle = title.empty() ? nullptr : title.c_str();
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_USENEWUI;
    PIDLIST_ABSOLUTE id = SHBrowseForFolderW(&bi);
    if (!id) return {};
    wchar_t path[MAX_PATH]{};
    const bool ok = SHGetPathFromIDListW(id, path) != FALSE;
    CoTaskMemFree(id);
    return ok ? fs::path(path) : fs::path();
}

} // namespace st::ui::filedialog
#endif
