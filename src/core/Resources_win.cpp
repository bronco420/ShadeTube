#include "core/Resources.h"

#include <windows.h>

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/Utf.h"

namespace st::res {

namespace {

struct Table {
    const detail::Embedded* entries;
    size_t count;
};

// st_embed_assets() (cmake/Assets.cmake): Windows XP cannot use quoted RCDATA names with llvm-rc, so the XP exe embeds
// assets/ the Linux way. registration runs from another file's static initializer, before main().
std::vector<Table>& tables() {
    static std::vector<Table> t;
    return t;
}
std::mutex& tablesMutex() {
    static std::mutex m;
    return m;
}

const std::unordered_map<std::string, std::string_view>& embeddedIndex() {
    static const std::unordered_map<std::string, std::string_view> map = [] {
        std::unordered_map<std::string, std::string_view> m;
        std::lock_guard lock(tablesMutex());
        for (const Table& t : tables())
            for (size_t i = 0; i < t.count; ++i)
                m.emplace(t.entries[i].name, std::string_view(t.entries[i].begin,
                                                              static_cast<size_t>(t.entries[i].end - t.entries[i].begin)));
        return m;
    }();
    return map;
}

} // namespace

std::string_view load(std::wstring_view name) {
    // Embedded table first (Windows XP): same names as the RCDATA resources of the Windows build.
    std::string embeddedKey = toUtf8(name);
    for (char& c : embeddedKey)
        if (c == '\\') c = '/';
    const auto& m = embeddedIndex();
    if (const auto it = m.find(embeddedKey); it != m.end()) return it->second;

    // resources.rc names are quoted strings ("icons/24/play.svg"); rc.exe keeps the quotes in the name.
    std::wstring key = L"\"";
    key += name;
    key += L'"';
    for (auto& c : key)
        if (c == L'\\') c = L'/';
    HRSRC info = FindResourceW(nullptr, key.c_str(), RT_RCDATA);
    if (!info) {
        std::wstring unquoted = key.substr(1, key.size() - 2);
        info = FindResourceW(nullptr, unquoted.c_str(), RT_RCDATA);
    }
    if (!info) return {};
    HGLOBAL handle = LoadResource(nullptr, info);
    if (!handle) return {};
    const void* data = LockResource(handle);
    return {static_cast<const char*>(data), SizeofResource(nullptr, info)};
}

bool exists(std::wstring_view name) { return !load(name).empty(); }

bool detail::registerEmbedded(const Embedded* table, size_t count) {
    std::lock_guard lock(tablesMutex());
    tables().push_back({table, count});
    return true;
}

} // namespace st::res
