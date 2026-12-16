#include "gfx/Device.h"

// Windows XP: the per-window frame target. A frame is drawn into a cairo image surface backed by a top-down 32-bpp
// DIB section (the pixels live in the kernel's shared memory), and end() BitBlts it to the window. There is no device
// to lose, no swap chain and no composition: drawing is CPU work, as on Linux, so Device itself is Device_linux.cpp.

#include "core/Log.h"

#include <windows.h>

#include <cairo.h>

#include <algorithm>

namespace st::gfx {

WindowTarget::WindowTarget(HWND hwnd) : hwnd_(hwnd) {}

WindowTarget::~WindowTarget() { destroy(); }

void WindowTarget::destroy() {
    if (cr_) {
        cairo_destroy(cr_);
        cr_ = nullptr;
    }
    if (surface_) {
        cairo_surface_destroy(surface_);
        surface_ = nullptr;
    }
    if (memDc_) {
        if (oldBitmap_) SelectObject(memDc_, oldBitmap_);
        oldBitmap_ = nullptr;
        DeleteDC(memDc_);
        memDc_ = nullptr;
    }
    if (dib_) {
        DeleteObject(dib_);
        dib_ = nullptr;
    }
    bits_ = nullptr;
    drawing_ = false;
}

void WindowTarget::create(uint32_t w, uint32_t h) {
    if (w == 0 || h == 0) return;
    destroy();
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(w);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(h);   // top-down: row 0 at the top, as cairo wants it
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(nullptr);
    memDc_ = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    if (!memDc_) return;
    dib_ = CreateDIBSection(memDc_, &bmi, DIB_RGB_COLORS, &bits_, nullptr, 0);
    if (!dib_ || !bits_) {
        destroy();
        return;
    }
    oldBitmap_ = SelectObject(memDc_, dib_);
    surface_ = cairo_image_surface_create_for_data(static_cast<unsigned char*>(bits_), CAIRO_FORMAT_ARGB32,
                                                   static_cast<int>(w), static_cast<int>(h),
                                                   static_cast<int>(w) * 4);
    if (cairo_surface_status(surface_) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface_);
        surface_ = nullptr;
        destroy();
        return;
    }
    width_ = w;
    height_ = h;
}

void WindowTarget::resize(UINT widthPx, UINT heightPx, float dpi) {
    dpi_ = dpi > 0 ? dpi : 96.f;
    if (widthPx == width_ && heightPx == height_ && surface_) return;
    if (widthPx == 0 || heightPx == 0) {
        // Minimized: keep nothing of the window's own (two buffers of its size).
        destroy();
        width_ = height_ = 0;
        return;
    }
    create(widthPx, heightPx);
}

cairo_t* WindowTarget::begin() {
    if (width_ == 0 || height_ == 0) return nullptr;
    if (!surface_) create(width_, height_);   // dropped by an idle release
    if (!surface_ || drawing_) return nullptr;
    cr_ = cairo_create(surface_);
    if (cairo_status(cr_) != CAIRO_STATUS_SUCCESS) {
        cairo_destroy(cr_);
        cr_ = nullptr;
        return nullptr;
    }
    drawing_ = true;
    cairo_set_operator(cr_, CAIRO_OPERATOR_SOURCE);
    cairo_paint(cr_);   // cleared: the frame is the whole window
    cairo_set_operator(cr_, CAIRO_OPERATOR_OVER);
    return cr_;
}

bool WindowTarget::end(UINT) {
    if (!drawing_ || !cr_) return false;
    const bool ok = cairo_status(cr_) == CAIRO_STATUS_SUCCESS;
    cairo_destroy(cr_);
    cr_ = nullptr;
    drawing_ = false;
    if (surface_) cairo_surface_flush(surface_);
    if (!ok) return false;
    if (!hwnd_ || !memDc_) return false;
    HDC dc = GetDC(hwnd_);
    if (!dc) return false;
    BitBlt(dc, 0, 0, static_cast<int>(width_), static_cast<int>(height_), memDc_, 0, 0, SRCCOPY);
    ReleaseDC(hwnd_, dc);
    return true;
}

void WindowTarget::abandon() {
    if (cr_) cairo_destroy(cr_);
    cr_ = nullptr;
    drawing_ = false;
}

void WindowTarget::release() {
    if (drawing_) abandon();
    destroy();   // the size stays: begin() builds the buffers again
}

} // namespace st::gfx
