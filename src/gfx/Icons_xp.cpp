#include "gfx/Icons.h"

// Icons on Windows XP: the same SVG files as the other backends, rendered by LunaSVG (plutovg rasterises into a
// premultiplied BGRA bitmap that is wrapped as a cairo image surface). Tinted icons are 8-bit alpha masks rasterised
// once per pixel size and painted through cairo_mask in any color; multi-color art is a cached bitmap up to 256 px and
// drawn from the document above that; recolored art (the logo mark's accent) is drawn from a document whose keyed fills
// were rewritten for the color. The stroke floor (strokes >= 1 device pixel below a grid's own size) edits the source's
// stroke-width attributes before it is parsed, as Icons_d2d does on the parsed document.

#include "core/Log.h"
#include "core/Resources.h"
#include "core/Utf.h"
#include "gfx/IconGrid.h"

#include <lunasvg/lunasvg.h>

#include <cairo.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <format>
#include <memory>
#include <string>
#include <unordered_map>

namespace st::gfx {

namespace {

constexpr int kMaxCachedColoredPx = 256;

struct Entry {
    cairo_surface_t* surface = nullptr;   // A8 (masks) or ARGB32 (colored)
    size_t bytes = 0;
};
std::unordered_map<std::string, Entry> g_cache;
struct SvgEntry {
    std::string source;                              // the file as it was read
    Color color{-1, -1, -1, -1};                     // the keyed fill the document has now
    float aspect = 1;
    std::unique_ptr<lunasvg::Document> doc;          // recolored for `color`
};
std::unordered_map<std::string, SvgEntry> g_svgs;
size_t g_bytes = 0;

void hookRelease() {
    static const int hook = Device::get().addReleaseHook([] { Icons::clear(); });
    (void)hook;
}

std::string_view loadFile(std::string_view name, int grid) {
    return res::load(toWide(std::format("icons/{}/{}.svg", grid, name)));
}

std::string_view loadSource(std::string_view name, int px) {
    if (name.find('/') != std::string_view::npos) return res::load(toWide(std::string(name) + ".svg"));
    for (int grid : icongrid::order(px))
        if (auto data = loadFile(name, grid); !data.empty()) return data;
    std::string buf;
    if (const auto current = icongrid::legacy(name, buf); !current.empty())
        for (int grid : icongrid::order(px))
            if (auto data = loadFile(current, grid); !data.empty()) return data;
    return {};
}

std::unique_ptr<lunasvg::Document> parse(std::string_view data) {
    if (data.empty()) return nullptr;
    return lunasvg::Document::loadFromData(std::string(data));
}

float viewBoxHeight(const lunasvg::Document& doc, float* aspect) {
    const double w = doc.width(), h = doc.height();
    if (aspect) *aspect = h > 0 ? static_cast<float>(w / h) : 1.f;
    return static_cast<float>(h > 0 ? h : 24.0);
}

// Every stroke-width="w" with w < `floor` raised to `floor` (viewBox units).
std::string withStrokeFloor(std::string_view svg, float floor) {
    std::string out;
    out.reserve(svg.size() + 32);
    constexpr std::string_view kAttr = "stroke-width=\"";
    size_t at = 0;
    while (true) {
        const size_t p = svg.find(kAttr, at);
        if (p == std::string_view::npos) break;
        const size_t v = p + kAttr.size();
        const size_t e = svg.find('"', v);
        if (e == std::string_view::npos) break;
        out.append(svg.substr(at, v - at));
        const std::string value(svg.substr(v, e - v));
        char* end = nullptr;
        const float w = std::strtof(value.c_str(), &end);
        if (end != value.c_str() && w > 0 && w < floor) out += std::format("{:.4f}", floor);
        else out += value;
        at = e;
    }
    out.append(svg.substr(at));
    return out;
}

std::string hex(const Color& c) {
    auto b = [](float v) { return static_cast<int>(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); };
    return std::format("#{:02X}{:02X}{:02X}", b(c.r), b(c.g), b(c.b));
}

// fill="<key>" -> fill="<color>" (with its alpha as fill-opacity) in the source text.
std::string recolor(const std::string& svg, const Color& key, const Color& color) {
    const std::string from = "fill=\"" + hex(key) + "\"";
    std::string fromLower = from;
    for (char& ch : fromLower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    fromLower.replace(0, 4, "fill");
    const std::string to = "fill=\"" + hex(color) + "\"" +
                           (color.a < 0.999f ? std::format(" fill-opacity=\"{:.3f}\"", std::max(0.f, color.a)) : "");
    std::string out;
    out.reserve(svg.size() + 64);
    size_t at = 0;
    while (true) {
        size_t p = svg.find(from, at);
        const size_t q = svg.find(fromLower, at);
        if (q != std::string::npos && (p == std::string::npos || q < p)) p = q;
        if (p == std::string::npos) break;
        out.append(svg, at, p - at);
        out += to;
        at = p + from.size();
    }
    out.append(svg, at, std::string::npos);
    return out;
}

// Renders `doc` into a cairo image surface of w x h: an A8 mask (just the alpha) or ARGB32 with the document's colors.
cairo_surface_t* rasterizeDocument(lunasvg::Document* doc, int w, int h, bool mask) {
    if (!doc) return nullptr;
    lunasvg::Bitmap bmp = doc->renderToBitmap(w, h);
    if (bmp.isNull()) return nullptr;
    const int bw = bmp.width(), bh = bmp.height();
    const int stride = bmp.stride();
    const uint8_t* src = bmp.data();
    if (!mask) {
        cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, bw, bh);
        if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) {
            cairo_surface_destroy(s);
            return nullptr;
        }
        cairo_surface_flush(s);
        uint8_t* dst = cairo_image_surface_get_data(s);
        const int dstStride = cairo_image_surface_get_stride(s);
        // lunasvg gives premultiplied BGRA bytes, the same layout as cairo's ARGB32 on a little-endian machine.
        for (int y = 0; y < bh; ++y)
            std::memcpy(dst + static_cast<size_t>(y) * dstStride, src + static_cast<size_t>(y) * stride,
                        static_cast<size_t>(std::min(stride, dstStride)));
        cairo_surface_mark_dirty(s);
        return s;
    }
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_A8, bw, bh);
    if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(s);
        return nullptr;
    }
    cairo_surface_flush(s);
    uint8_t* dst = cairo_image_surface_get_data(s);
    const int dstStride = cairo_image_surface_get_stride(s);
    for (int y = 0; y < bh; ++y) {
        const uint8_t* srow = src + static_cast<size_t>(y) * stride;
        uint8_t* drow = dst + static_cast<size_t>(y) * dstStride;
        for (int x = 0; x < bw; ++x) drow[x] = srow[x * 4 + 3];
    }
    cairo_surface_mark_dirty(s);
    return s;
}

cairo_surface_t* rasterize(std::string_view name, int px, bool mask) {
    const auto data = loadSource(name, px);
    if (data.empty()) {
        ST_LOG_WARN("icons", "missing icon '{}'", std::string(name));
        return nullptr;
    }
    auto doc = parse(data);
    if (!doc) return nullptr;
    float aspect = 1;
    const float vbH = viewBoxHeight(*doc, &aspect);
    if (name.find('/') == std::string_view::npos && vbH > static_cast<float>(px)) {
        doc = parse(withStrokeFloor(data, vbH / static_cast<float>(px)));
        if (!doc) return nullptr;
    }
    const int w = std::max(1, static_cast<int>(std::lround(px * aspect)));
    return rasterizeDocument(doc.get(), w, px, mask);
}

Entry* lookupEntry(std::string_view name, int px, bool mask) {
    std::string key(name);
    key += mask ? '@' : '#';
    key += std::to_string(px);
    if (auto it = g_cache.find(key); it != g_cache.end()) return &it->second;
    hookRelease();
    cairo_surface_t* s = rasterize(name, px, mask);
    if (!s) return nullptr;
    Entry e{s, static_cast<size_t>(cairo_image_surface_get_stride(s)) * cairo_image_surface_get_height(s)};
    g_bytes += e.bytes;
    return &(g_cache[key] = std::move(e));
}

cairo_surface_t* lookup(std::string_view name, int px, bool mask) {
    Entry* e = lookupEntry(name, px, mask);
    return e ? e->surface : nullptr;
}

SvgEntry* loadDocument(std::string_view name) {
    const std::string id(name);
    auto& e = g_svgs[id];
    if (!e.source.empty()) return &e;
    hookRelease();
    const auto data = loadSource(name, 24);
    if (data.empty()) {
        ST_LOG_WARN("icons", "missing icon '{}'", std::string(name));
        e.source = " ";
        return nullptr;
    }
    e.source.assign(data);
    if (auto doc = parse(e.source)) viewBoxHeight(*doc, &e.aspect);
    return &e;
}

// The document filling `r` (its viewBox scales the drawing to the viewport), origin pixel-snapped.
void drawDocument(cairo_t* cr, lunasvg::Document* doc, const Rect& r, float scale) {
    if (!doc || r.w <= 0 || r.h <= 0) return;
    const int w = std::max(1, static_cast<int>(std::lround(r.w * scale)));
    const int h = std::max(1, static_cast<int>(std::lround(r.h * scale)));
    cairo_surface_t* s = rasterizeDocument(doc, w, h, false);
    if (!s) return;
    cairo_save(cr);
    cairo_translate(cr, std::round(r.x * scale) / scale, std::round(r.y * scale) / scale);
    cairo_scale(cr, 1.0 / scale, 1.0 / scale);
    cairo_set_source_surface(cr, s, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_clip(cr);
    cairo_paint(cr);
    cairo_restore(cr);
    cairo_surface_destroy(s);
}

// A device-pixel surface placed at the pixel-snapped `box` origin (DIPs; `scale` pixels each).
void place(cairo_t* cr, float x, float y, float scale) {
    cairo_translate(cr, std::round(x * scale) / scale, std::round(y * scale) / scale);
    cairo_scale(cr, 1.0 / scale, 1.0 / scale);
}

} // namespace

void Icons::draw(cairo_t* cr, std::string_view name, const Rect& r, const Color& color, float scale) {
    if (color.a <= 0.001f) return;
    const int px = static_cast<int>(std::round(std::min(r.w, r.h) * scale));
    if (px <= 0) return;
    cairo_surface_t* mask = lookup(name, px, true);
    if (!mask) return;
    const float w = static_cast<float>(cairo_image_surface_get_width(mask)), h = static_cast<float>(px);
    const Rect box = r.center(w / scale, h / scale);
    cairo_save(cr);
    place(cr, box.x, box.y, scale);
    cairo_set_source_rgba(cr, color.r, color.g, color.b, std::min(1.f, color.a));
    cairo_mask_surface(cr, mask, 0, 0);
    cairo_restore(cr);
}

void Icons::drawColored(cairo_t* cr, std::string_view name, const Rect& r, float scale, float opacity) {
    const int px = static_cast<int>(std::round(r.h * scale));
    if (px <= 0 || opacity <= 0.001f) return;
    if (px > kMaxCachedColoredPx && opacity >= 0.999f) {   // large artwork: from the document, no bitmap per size
        if (SvgEntry* e = loadDocument(name)) {
            if (auto doc = parse(e->source))
                drawDocument(cr, doc.get(), {r.x, r.cy() - r.h * 0.5f, r.h * e->aspect, r.h}, scale);
            return;
        }
    }
    cairo_surface_t* bmp = lookup(name, px, false);
    if (!bmp) return;
    const float w = static_cast<float>(cairo_image_surface_get_width(bmp)), h = static_cast<float>(px);
    cairo_save(cr);
    place(cr, r.x, r.cy() - h / scale * 0.5f, scale);
    cairo_set_source_surface(cr, bmp, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_clip(cr);
    cairo_paint_with_alpha(cr, opacity);
    cairo_restore(cr);
}

void Icons::drawRecolored(cairo_t* cr, std::string_view name, const Rect& r, float scale, const Color& key,
                          const Color& color) {
    if (r.w <= 0 || r.h <= 0) return;
    SvgEntry* e = loadDocument(name);
    if (!e) return;
    if (!e->doc || !(color == e->color)) {   // the accent cross-fades: a new document when the color moves
        if (auto doc = parse(recolor(e->source, key, color))) {
            e->doc = std::move(doc);
            e->color = color;
        }
    }
    drawDocument(cr, e->doc.get(), r, scale);
}

void Icons::clear() {
    for (auto& [k, e] : g_cache) cairo_surface_destroy(e.surface);
    g_cache.clear();
    g_svgs.clear();
    g_bytes = 0;
}

size_t Icons::memoryBytes() { return g_bytes; }
size_t Icons::count() { return g_cache.size() + g_svgs.size(); }

} // namespace st::gfx
