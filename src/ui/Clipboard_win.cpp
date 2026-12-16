#include "ui/Clipboard.h"

#include "ui/Window.h"

#include <windows.h>

#include <algorithm>
#include <cstring>

namespace st::ui::clipboard {

void setText(Window* owner, const std::wstring& s) {
    if (!OpenClipboard(owner ? owner->hwnd() : nullptr)) return;
    EmptyClipboard();
    const size_t bytes = (s.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        memcpy(GlobalLock(h), s.c_str(), bytes);
        GlobalUnlock(h);
        SetClipboardData(CF_UNICODETEXT, h);
    }
    CloseClipboard();
}

void readText(Window* owner, std::function<void(std::wstring text)> done) {
    std::wstring out;
    if (OpenClipboard(owner ? owner->hwnd() : nullptr)) {
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
            if (auto* p = static_cast<const wchar_t*>(GlobalLock(h))) {
                out = p;
                GlobalUnlock(h);
            }
        }
        CloseClipboard();
    }
    if (done) done(std::move(out));
}

#ifdef ST_XP
// Windows XP has no PNG on the clipboard (that is the Linux/GDK path): offer a CF_DIB, which every XP app can paste.
// The source is premultiplied BGRA top-down; CF_DIB is straight-alpha 32 bpp BI_RGB bottom-up.
bool setImage(const uint8_t* bgra, int width, int height, int stride) {
    if (!bgra || width <= 0 || height <= 0 || stride < width * 4) return false;
    const size_t pixels = static_cast<size_t>(width) * static_cast<size_t>(height);
    const size_t bytes = sizeof(BITMAPINFOHEADER) + pixels * 4;
    if (!OpenClipboard(nullptr)) return false;
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!h) {
        CloseClipboard();
        return false;
    }
    auto* p = static_cast<uint8_t*>(GlobalLock(h));
    if (!p) {
        GlobalFree(h);
        CloseClipboard();
        return false;
    }
    auto* bi = reinterpret_cast<BITMAPINFOHEADER*>(p);
    *bi = {};
    bi->biSize = sizeof(BITMAPINFOHEADER);
    bi->biWidth = width;
    bi->biHeight = height;   // bottom-up
    bi->biPlanes = 1;
    bi->biBitCount = 32;
    bi->biCompression = BI_RGB;
    bi->biSizeImage = static_cast<DWORD>(pixels * 4);
    auto* dst = p + sizeof(BITMAPINFOHEADER);
    for (int y = height - 1; y >= 0; --y) {
        const uint8_t* src = bgra + static_cast<size_t>(y) * static_cast<size_t>(stride);
        for (int x = 0; x < width; ++x) {
            const uint8_t a = src[3];
            if (a == 0 || a == 255) {
                dst[0] = src[0];
                dst[1] = src[1];
                dst[2] = src[2];
            } else {
                dst[0] = static_cast<uint8_t>(std::min(255, src[0] * 255 / a));
                dst[1] = static_cast<uint8_t>(std::min(255, src[1] * 255 / a));
                dst[2] = static_cast<uint8_t>(std::min(255, src[2] * 255 / a));
            }
            dst[3] = 0;
            src += 4;
            dst += 4;
        }
    }
    GlobalUnlock(h);
    if (!SetClipboardData(CF_DIB, h)) {
        GlobalFree(h);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}
#endif

} // namespace st::ui::clipboard
