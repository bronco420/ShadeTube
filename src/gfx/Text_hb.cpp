#include "gfx/Text.h"

// Text on Windows XP: HarfBuzz shapes, FreeType rasterises through cairo's FT font backend, and the layout rules are
// Text_pango.cpp's (which follow DirectWrite's):
//   - uniform line spacing: line i's top at i * size * lineHeight, its baseline 80 % of a line below (DirectWrite's
//     DWRITE_LINE_SPACING_METHOD_UNIFORM with baseline = 0.8 * lineHeight).
//   - weight and optical size through the variable axes (wght, opsz = clamp(size, 12, 96)), sizes in DIPs.
//   - DirectWrite's wrapping and trimming (TextLayout::applyWidth): words wrapped (a longer one overflows), the lines
//     that fit the box shown, a line too wide or cut off cut short with "…" and measured that way.
//   - tracking as letter spacing, Turkish casing and shaping (tr-TR).
// Glyphs are drawn unhinted at fractional positions (layout independent of the scale factor), grayscale antialiased:
// the same cairo font options the Linux build asks Pango for.
//
// There is no fontconfig on XP, so the bundled fonts (and any installed family the user picks) are opened by file with
// FreeType; installed families are enumerated once from %WINDIR%\Fonts.

#include "core/Log.h"
#include "core/Resources.h"
#include "core/Utf.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SFNT_NAMES_H
#include FT_TRUETYPE_TABLES_H

#include <hb-ot.h>
#include <hb.h>

#include <cairo-ft.h>
#include <cairo.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <tuple>
#include <unordered_map>

namespace st::gfx {

cairo_font_face_t* cairoFaceFor(int face);   // the face slot's cairo font face (defined below)

namespace {

FT_Library g_ft = nullptr;

struct FaceSlot {
    FT_Face ft = nullptr;
    hb_face_t* hb = nullptr;
    cairo_font_face_t* cairo = nullptr;
    std::string family;   // UTF-8, as the font names itself
    std::string path;
    std::vector<char> bytes;   // embedded fonts: FT reads from here
    int faceIndex = 0;
    bool variable = false;
};

std::vector<std::unique_ptr<FaceSlot>> g_faces;   // 0 = bundled UI font, 1 = bundled mono, then installed on demand
std::wstring g_bundled = L"Bricolage Grotesque";
std::wstring g_display = L"Bricolage Grotesque";
std::wstring g_uiChoice;
std::wstring g_mono = L"JetBrains Mono";
uint64_t g_fontGeneration = 0;
std::vector<std::wstring> g_installed;
bool g_installedListed = false;
std::unordered_map<std::string, std::pair<std::string, int>> g_installedFiles;   // lowercase family -> (file, face)
std::map<std::tuple<int, int, int, int>, hb_font_t*> g_hbFonts;                 // (face, size26.6, wght, opsz)
cairo_font_options_t* g_fontOptions = nullptr;

constexpr const wchar_t* kEllipsisW = L"\x2026";

std::string lowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool isNewline(wchar_t c) { return c == L'\n' || c == L'\r' || c == 0x2028 || c == 0x2029 || c == 0x85; }
bool isSpace(wchar_t c) {
    return c == L' ' || c == L'\t' || c == 0xA0 || c == 0x3000 || (c >= 0x2000 && c <= 0x200B);
}

// The family name a face names itself, as UTF-8 ("Bricolage Grotesque").
std::string faceFamily(FT_Face face) {
    std::string name;
    if (face->family_name) name = face->family_name;
    if (name.empty()) return name;
    // FT gives Latin-1-ish bytes: they are UTF-8 already for the fonts Windows ships.
    return name;
}

cairo_font_options_t* fontOptions() {
    if (g_fontOptions) return g_fontOptions;
    g_fontOptions = cairo_font_options_create();
    cairo_font_options_set_hint_metrics(g_fontOptions, CAIRO_HINT_METRICS_OFF);   // advances independent of the scale
    cairo_font_options_set_hint_style(g_fontOptions, CAIRO_HINT_STYLE_SLIGHT);
    cairo_font_options_set_antialias(g_fontOptions, CAIRO_ANTIALIAS_GRAY);
    return g_fontOptions;
}

bool ensureFt() {
    if (g_ft) return true;
    if (FT_Init_FreeType(&g_ft) != 0) {
        ST_LOG_ERROR("fonts", "FreeType could not start");
        g_ft = nullptr;
        return false;
    }
    return true;
}

void makeDerived(FaceSlot& slot) {
    // An embedded face carries its bytes (the same ones FreeType reads): shaping must see those, not a file. Only a
    // face loaded from disk (an installed font) is handed to HarfBuzz as a path, which it reads itself.
    hb_blob_t* blob = nullptr;
    if (!slot.bytes.empty())
        blob = hb_blob_create(reinterpret_cast<const char*>(slot.bytes.data()),
                              static_cast<unsigned>(slot.bytes.size()), HB_MEMORY_MODE_READONLY, nullptr, nullptr);
    else if (slot.path.size())
        blob = hb_blob_create_from_file(slot.path.c_str());
    if (!blob || hb_blob_get_length(blob) == 0) {
        if (blob) hb_blob_destroy(blob);
        blob = hb_blob_get_empty();
        ST_LOG_WARN("fonts", "font face '{}' has no readable data: text will fall back to .notdef", slot.path);
    }
    slot.hb = hb_face_create(blob, static_cast<unsigned>(slot.faceIndex));
    if (blob != hb_blob_get_empty()) hb_blob_destroy(blob);
    slot.cairo = cairo_ft_font_face_create_for_ft_face(slot.ft, 0);
    slot.variable = hb_ot_var_has_data(slot.hb);
}

int loadEmbedded(const wchar_t* resource, const char* name) {
    if (!ensureFt()) return -1;
    const auto data = res::load(resource);
    if (data.empty()) {
        ST_LOG_WARN("fonts", "embedded font missing: {}", toUtf8(std::wstring_view(resource)));
        return -1;
    }
    auto slot = std::make_unique<FaceSlot>();
    slot->bytes.assign(data.begin(), data.end());
    slot->path = name;
    if (FT_New_Memory_Face(g_ft, reinterpret_cast<const FT_Byte*>(slot->bytes.data()),
                           static_cast<FT_Long>(slot->bytes.size()), 0, &slot->ft) != 0) {
        ST_LOG_WARN("fonts", "cannot open embedded font {}", name);
        return -1;
    }
    slot->family = faceFamily(slot->ft);
    makeDerived(*slot);
    const int idx = static_cast<int>(g_faces.size());
    g_faces.push_back(std::move(slot));
    return idx;
}

// Every family name the system's fonts carry, first file wins (a family is one picker entry).
void scanInstalled() {
    if (g_installedListed) return;
    g_installedListed = true;
    if (!ensureFt()) return;
    wchar_t winDir[MAX_PATH] = {};
    const UINT n = GetWindowsDirectoryW(winDir, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    const std::wstring dir = std::wstring(winDir) + L"\\Fonts\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE find = FindFirstFileW(dir.c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return;
    size_t total = 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring name = fd.cFileName;
        const size_t dot = name.find_last_of(L'.');
        if (dot == std::wstring::npos) continue;
        std::wstring ext = name.substr(dot);
        for (wchar_t& c : ext) c = static_cast<wchar_t>(std::towlower(c));
        if (ext != L".ttf" && ext != L".otf" && ext != L".ttc") continue;
        const std::wstring path = std::wstring(winDir) + L"\\Fonts\\" + fd.cFileName;
        FT_Face face = nullptr;
        if (FT_New_Face(g_ft, toUtf8(path).c_str(), 0, &face) != 0 || !face) continue;
        // A collection: every face in it can name a family of its own.
        const long count = face->num_faces > 0 ? face->num_faces : 1;
        for (long i = 0; i < count; ++i) {
            FT_Face f = face;
            if (i > 0) {
                if (FT_New_Face(g_ft, toUtf8(path).c_str(), i, &f) != 0) break;
            }
            std::string fam = faceFamily(f);
            if (!fam.empty() && fam[0] != '.' && fam[0] != '@') {
                // Bold / italic faces name themselves "Arial Bold": the picker lists the family.
                const std::string key = lowerAscii(fam);
                if (!g_installedFiles.count(key)) g_installedFiles[key] = {toUtf8(path), static_cast<int>(i)};
                if (i > 0) FT_Done_Face(f);
            } else if (i > 0) {
                FT_Done_Face(f);
            }
            ++total;
        }
        FT_Done_Face(face);
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    g_installed.reserve(g_installedFiles.size());
    for (const auto& [key, file] : g_installedFiles) {
        // The key is the lowercased family: show it as the font writes it, which is the file's name for the common
        // ones. A name that is not pure ASCII stays as it was read.
        g_installed.push_back(toWide(key));
    }
    std::sort(g_installed.begin(), g_installed.end(), [](const std::wstring& a, const std::wstring& b) {
        return toLowerTr(a) < toLowerTr(b);
    });
    ST_LOG_INFO("fonts", "{} usable font families of {} faces", g_installed.size(), total);
}

// The face slot for a family name ("" = the bundled UI font), loading an installed one on first use.
int faceFor(const std::wstring& family) {
    if (family.empty()) return 0;
    const std::string key = lowerAscii(toUtf8(family));
    if (g_faces.size() > 0 && lowerAscii(g_faces[0]->family) == key) return 0;
    if (g_faces.size() > 1 && lowerAscii(g_faces[1]->family) == key) return 1;
    // Already loaded?
    for (size_t i = 2; i < g_faces.size(); ++i)
        if (lowerAscii(g_faces[i]->family) == key) return static_cast<int>(i);
    scanInstalled();
    const auto it = g_installedFiles.find(key);
    if (it == g_installedFiles.end() || !ensureFt()) return 0;
    auto slot = std::make_unique<FaceSlot>();
    slot->path = it->second.first;
    slot->faceIndex = it->second.second;
    if (FT_New_Face(g_ft, slot->path.c_str(), slot->faceIndex, &slot->ft) != 0) return 0;
    slot->family = faceFamily(slot->ft);
    makeDerived(*slot);
    const int idx = static_cast<int>(g_faces.size());
    g_faces.push_back(std::move(slot));
    return idx;
}

hb_font_t* hbFont(int face, float size, float weight, float opsz) {
    if (face < 0 || static_cast<size_t>(face) >= g_faces.size()) return nullptr;
    const int sizeQ = static_cast<int>(std::lround(std::max(1.f, size) * 64.f));
    const int wght = static_cast<int>(std::lround(std::clamp(weight, 100.f, 1000.f)));
    const int ops = static_cast<int>(std::lround(opsz));
    const auto key = std::make_tuple(face, sizeQ, wght, ops);
    if (auto it = g_hbFonts.find(key); it != g_hbFonts.end()) return it->second;
    hb_font_t* font = hb_font_create(g_faces[static_cast<size_t>(face)]->hb);
    hb_ot_font_set_funcs(font);
    hb_font_set_scale(font, sizeQ, sizeQ);
    if (g_faces[static_cast<size_t>(face)]->variable) {
        if (ops > 0) {
            hb_variation_t vars[2] = {{HB_TAG('w', 'g', 'h', 't'), static_cast<float>(wght)},
                                      {HB_TAG('o', 'p', 's', 'z'), static_cast<float>(ops)}};
            hb_font_set_variations(font, vars, 2);
        } else {
            hb_variation_t vars[1] = {{HB_TAG('w', 'g', 'h', 't'), static_cast<float>(wght)}};
            hb_font_set_variations(font, vars, 1);
        }
    }
    g_hbFonts.emplace(key, font);
    return font;
}

// The x of a display index, given the shaped runs: a ligature's interior positions keep its left edge.
void fillXAt(std::vector<float>& xAt, const std::vector<TextLayout::Run>& runs, size_t displaySize, float total) {
    xAt.assign(displaySize + 1, 0.f);
    size_t cur = 0;
    float last = 0;
    for (const auto& run : runs) {
        for (const auto& g : run.glyphs) {
            const size_t c = std::min<size_t>(g.cluster, displaySize);
            while (cur < c) xAt[cur++] = last;
            if (cur == c) {
                xAt[c] = g.x;
                last = g.x;
            }
        }
    }
    while (cur <= displaySize) xAt[cur++] = total;
}

} // namespace

// ---- TextLayout ---------------------------------------------------------------------------------------------------

TextLayout::TextLayout(std::wstring_view text, const Params& params) : text_(text), p_(params) {
    p_.maxWidth = std::max(1.f, p_.maxWidth);
    offsets_.resize(text_.size() + 1);
    for (size_t i = 0; i <= text_.size(); ++i) offsets_[i] = static_cast<int>(i);
    setDisplay(text_, offsets_, false);
    applyWidth();
}

TextLayout::~TextLayout() = default;

void TextLayout::SetMaxWidth(float w) {
    w = std::max(1.f, w);
    if (w == p_.maxWidth) return;
    p_.maxWidth = w;
    applyWidth();
}

uint32_t TextLayout::positionAt(uint32_t displayIndex) const {
    if (offsets_.empty()) return 0;
    const auto it = std::lower_bound(offsets_.begin(), offsets_.end(), static_cast<int>(displayIndex));
    return static_cast<uint32_t>(std::min<size_t>(static_cast<size_t>(it - offsets_.begin()), offsets_.size() - 1));
}

uint32_t TextLayout::displayIndex(uint32_t pos) const {
    if (offsets_.empty()) return 0;
    return static_cast<uint32_t>(offsets_[std::min<size_t>(pos, offsets_.size() - 1)]);
}

bool TextLayout::isCursorPosition(uint32_t i) const {
    if (i == 0 || i >= display_.size()) return true;
    const wchar_t c = display_[i];
    if (c >= 0xDC00 && c <= 0xDFFF) return false;   // a surrogate pair is one character
    if (c == 0x200D) return false;                  // ZWJ
    if (hb_unicode_combining_class(hb_unicode_funcs_get_default(), static_cast<hb_codepoint_t>(c)) != 0)
        return false;
    return true;
}

void TextLayout::setDisplay(std::wstring display, const std::vector<int>& offsets, bool modified) {
    display_ = std::move(display);
    offsets_ = offsets;
    if (offsets_.size() != text_.size() + 1) offsets_.resize(text_.size() + 1, static_cast<int>(display_.size()));
    modified_ = modified;
    pinned_ = false;
    shape();
}

// Shapes the display text: the base style over the whole of it, each emphasized range with its own weight in a run of
// its own (kerning across an emphasis boundary is lost, as with Pango's attributes).
void TextLayout::shape() {
    runs_.clear();
    struct Seg {
        uint32_t from, to;
        float weight;
        const Color* color;
    };
    std::vector<Seg> segs;
    std::vector<const Emphasis*> spans;
    for (const auto& e : emphasis_) {
        const uint32_t a = displayIndex(e.pos), b = displayIndex(std::min<uint32_t>(e.pos + e.len, length()));
        if (b > a) spans.push_back(&e);
    }
    std::sort(spans.begin(), spans.end(), [this](const Emphasis* a, const Emphasis* b) {
        return displayIndex(a->pos) < displayIndex(b->pos);
    });
    uint32_t at = 0;
    for (const Emphasis* e : spans) {
        const uint32_t a = displayIndex(e->pos), b = displayIndex(std::min<uint32_t>(e->pos + e->len, length()));
        if (a > at) segs.push_back({at, a, p_.weight, nullptr});
        segs.push_back({std::max(a, at), b, e->weight, &e->color});
        at = std::max(at, b);
    }
    if (at < display_.size()) segs.push_back({at, static_cast<uint32_t>(display_.size()), p_.weight, nullptr});
    if (segs.empty()) segs.push_back({0, static_cast<uint32_t>(display_.size()), p_.weight, nullptr});

    const int baseFace = p_.monoFace;
    const float opsz = p_.opsz;
    const float trackingPx = p_.tracking;
    float x = 0;
    for (const Seg& seg : segs) {
        if (seg.to <= seg.from) continue;
        hb_font_t* font = hbFont(baseFace, p_.size, seg.weight, opsz);
        Run run;
        run.face = baseFace;
        run.size = p_.size;
        run.weight = seg.weight;
        run.opsz = opsz;
        run.first = seg.from;
        run.end = seg.to;
        run.x = x;
        if (seg.color) run.color = *seg.color;
        if (font && seg.to > seg.from) {
            hb_buffer_t* buf = hb_buffer_create();
            hb_buffer_set_cluster_level(buf, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
            hb_buffer_add_utf16(buf, reinterpret_cast<const uint16_t*>(display_.data()),
                                static_cast<int>(display_.size()), seg.from, static_cast<int>(seg.to - seg.from));
            hb_buffer_guess_segment_properties(buf);
            hb_buffer_set_language(buf, hb_language_from_string("tr", -1));
            hb_shape(font, buf, nullptr, 0);
            unsigned n = 0;
            const hb_glyph_info_t* info = hb_buffer_get_glyph_infos(buf, &n);
            const hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buf, &n);
            run.glyphs.reserve(n);
            float pen = 0;
            for (unsigned i = 0; i < n; ++i) {
                GlyphItem g;
                g.gid = info[i].codepoint;
                g.x = x + pen + static_cast<float>(pos[i].x_offset) / 64.f;
                g.y = -static_cast<float>(pos[i].y_offset) / 64.f;
                g.cluster = info[i].cluster;
                run.glyphs.push_back(g);
                pen += static_cast<float>(pos[i].x_advance) / 64.f;
                if (i + 1 < n) pen += trackingPx;   // letter spacing, as DirectWrite adds it per character
            }
            run.advance = pen;
            hb_buffer_destroy(buf);
        }
        x += run.advance;
        runs_.push_back(std::move(run));
    }
    fillXAt(xAt_, runs_, display_.size(), x);
}

float TextLayout::advance(std::wstring_view s) const {
    if (s.empty() || g_faces.empty()) return 0;
    hb_font_t* font = hbFont(p_.monoFace, p_.size, p_.weight, p_.opsz);
    if (!font) return 0;
    hb_buffer_t* buf = hb_buffer_create();
    hb_buffer_set_cluster_level(buf, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
    hb_buffer_add_utf16(buf, reinterpret_cast<const uint16_t*>(s.data()), static_cast<int>(s.size()), 0,
                        static_cast<int>(s.size()));
    hb_buffer_guess_segment_properties(buf);
    hb_buffer_set_language(buf, hb_language_from_string("tr", -1));
    hb_shape(font, buf, nullptr, 0);
    unsigned n = 0;
    const hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buf, &n);
    float pen = 0;
    for (unsigned i = 0; i < n; ++i) pen += static_cast<float>(pos[i].x_advance) / 64.f + p_.tracking;
    hb_buffer_destroy(buf);
    return pen;
}

// Breaks the display text into lines: at every newline, and (wrapping) at the last space that fits the box, a word
// wider than the whole box overflowing it as on Windows.
void TextLayout::breakLines() const {
    breaks_.clear();
    const bool wrap = p_.wrap && !pinned_;
    const uint32_t n = static_cast<uint32_t>(display_.size());
    uint32_t start = 0, lastBreak = 0;
    auto flush = [&](uint32_t end) {
        breaks_.emplace_back(start, std::max(end, start));
        start = end;
        lastBreak = end;
    };
    for (uint32_t i = 0; i < n; ++i) {
        if (isNewline(display_[i])) {
            flush(i + 1);
            continue;
        }
        if (wrap) {
            const float w = xAt_[i + 1] - xAt_[start];
            if (w > p_.maxWidth + 0.01f && lastBreak > start) {
                flush(lastBreak);
                i = lastBreak - 1;   // the character after the break is examined again
                continue;
            }
            if (isSpace(display_[i])) lastBreak = i + 1;
        }
    }
    breaks_.emplace_back(start, n);
}

namespace {

// The display index where `line` stops being text (its newline characters dropped).
uint32_t contentEnd(const std::wstring& d, uint32_t end) {
    while (end > 0 && isNewline(d[end - 1])) --end;
    return end;
}

// The same without its trailing whitespace.
uint32_t stripEnd(const std::wstring& d, uint32_t from, uint32_t to) {
    while (to > from && isSpace(d[to - 1])) --to;
    return to;
}

} // namespace

void TextLayout::applyWidth() {
    if (modified_) {
        offsets_.resize(text_.size() + 1);
        for (size_t i = 0; i <= text_.size(); ++i) offsets_[i] = static_cast<int>(i);
        display_ = text_;
        modified_ = false;
        pinned_ = false;
        shape();
    }
    trimmed_.clear();
    invalidate();
    breakLines();
    if (!p_.trims) return;

    int limit = 0x7fffffff;
    if (p_.maxLines > 0) limit = p_.maxLines;
    else if (p_.maxHeight > 0 && p_.maxHeight < 99999.f)
        limit = std::max(1, static_cast<int>(std::floor((p_.maxHeight + 0.01f) / std::max(0.01f, p_.lineHeight))));

    const int count = static_cast<int>(breaks_.size());
    const int shown = std::min(count, limit);
    const float w = p_.maxWidth;
    auto lineStart = [&](int i) { return breaks_[static_cast<size_t>(i)].first; };
    auto lineContentEnd = [&](int i) { return contentEnd(display_, breaks_[static_cast<size_t>(i)].second); };
    auto overflows = [&](int i) {
        const uint32_t s = lineStart(i), e = stripEnd(display_, s, lineContentEnd(i));
        return (xAt_[e] - xAt_[s]) > w + 0.5f;
    };
    bool change = count > shown;
    for (int i = 0; i < shown && !change; ++i) change = overflows(i);
    if (!change) return;

    if (ellipsisW_ < 0) ellipsisW_ = advance(kEllipsisW);
    // The end (a cluster boundary, the whitespace before it dropped) of the longest run of line i that fits with "…".
    auto fit = [&](int i) {
        const uint32_t s = lineStart(i);
        const uint32_t e = lineContentEnd(i);
        uint32_t p = e;
        while (p > s) {
            --p;
            if (!isCursorPosition(p)) continue;
            const uint32_t cut = stripEnd(display_, s, p);
            if ((xAt_[cut] - xAt_[s]) + ellipsisW_ <= w + 0.5f) return cut;
        }
        return s;
    };

    std::wstring out;
    out.reserve(text_.size() + 8);
    std::vector<int> offsets(text_.size() + 1, 0);
    size_t p = 0;   // the next text position to map
    const size_t len = text_.size();
    auto dropTo = [&](uint32_t d) {   // positions before display index `d` not shown: they map to here
        while (p < len && static_cast<uint32_t>(p) < d) offsets[p++] = static_cast<int>(out.size());
    };
    auto copy = [&](uint32_t a, uint32_t b) {   // text [a, b) shown
        dropTo(a);
        const int shift = static_cast<int>(out.size()) - static_cast<int>(a);
        while (p < len && static_cast<uint32_t>(p) < b) {
            offsets[p] = static_cast<int>(p) + shift;
            ++p;
        }
        out.append(text_, a, static_cast<size_t>(b - a));
    };
    for (int i = 0; i < shown; ++i) {
        const uint32_t start = lineStart(i), end = lineContentEnd(i);
        const uint32_t rawEnd = breaks_[static_cast<size_t>(i)].second;
        const uint32_t next = i + 1 < count ? lineStart(i + 1) : static_cast<uint32_t>(text_.size());
        const bool hard = rawEnd < next || rawEnd > end;   // a paragraph delimiter follows
        const bool last = i + 1 == shown;
        const bool cut = (last && count > shown && !hard) || overflows(i);
        if (cut) {
            copy(start, fit(i));
            dropTo(end);
            out += kEllipsisW;
        } else {
            copy(start, end);
        }
        trimmed_.push_back(cut);
        if (last) break;
        if (hard) copy(end, next);
        else out += L'\n';   // where it wrapped: pinned
    }
    dropTo(static_cast<uint32_t>(text_.size()));
    offsets[len] = static_cast<int>(out.size());
    setDisplay(out, offsets, true);
    pinned_ = true;   // every line is pinned: no wrapping
    invalidate();
}

void TextLayout::emphasize(uint32_t pos, uint32_t len, float weight, const Color& color) {
    emphasis_.push_back({pos, len, weight, color});
    spaceW_ = ellipsisW_ = -1;
    if (modified_) {
        offsets_.resize(text_.size() + 1);
        for (size_t i = 0; i <= text_.size(); ++i) offsets_[i] = static_cast<int>(i);
        display_ = text_;
        modified_ = false;
        pinned_ = false;
    }
    shape();
    applyWidth();   // a heavier run is wider: trimmed again
}

const std::vector<TextLayout::Line>& TextLayout::lines() const {
    if (linesValid_) return lines_;
    linesValid_ = true;
    lines_.clear();
    ranges_.clear();
    breakLines();
    // Every Line holds a pointer into ranges_: the two vectors must not reallocate while the lines are built.
    ranges_.reserve(breaks_.size());
    lines_.reserve(breaks_.size());
    const uint32_t len = length();
    const int align = p_.align;
    for (size_t i = 0; i < breaks_.size(); ++i) {
        const uint32_t s = breaks_[i].first, e = breaks_[i].second;
        const uint32_t content = contentEnd(display_, e);
        const uint32_t stripped = stripEnd(display_, s, content);
        Line l{};
        ranges_.push_back({s, std::min(e, display_.size())});
        l.line = &ranges_.back();
        l.width = xAt_[e] - xAt_[s];
        l.visible = xAt_[stripped] - xAt_[s];
        l.pangoX = 0;
        l.start = positionAt(s);
        l.end = i + 1 < breaks_.size() ? positionAt(breaks_[i + 1].first) : len;
        if (l.end < l.start) l.end = l.start;
        uint32_t t = l.end;
        while (t > l.start && isNewline(text_[t - 1])) --t;
        l.newline = l.end - t;
        uint32_t sp = t;
        while (sp > l.start && isSpace(text_[sp - 1])) --sp;
        l.trailingSpace = t - sp;
        const float box = p_.maxWidth;
        l.x = align == 1 ? (box - l.visible) * 0.5f : align == 2 ? box - l.visible : 0.f;
        l.trimmed = i < trimmed_.size() && trimmed_[i];
        lines_.push_back(l);
    }
    return lines_;
}

// ---- drawing ------------------------------------------------------------------------------------------------------

void textShowLine(cairo_t* cr, const TextLayout* layout, const TextLayout::Line& line, double originX, double originY) {
    if (!layout || !line.line) return;
    const auto* range = static_cast<const TextLayout::Range*>(line.line);
    const auto& runs = layout->runs();
    std::vector<cairo_glyph_t> glyphs;
    cairo_save(cr);
    // Glyph x positions are absolute across the whole shaped paragraph; a line starts at the first glyph it owns, so
    // that is the origin each of its glyphs is measured from (wrapped and multi-line text otherwise drifts right by the
    // width of the lines before it).
    double lineBase = 0;
    bool haveBase = false;
    for (const auto& run : runs) {
        if (run.face < 0 || run.glyphs.empty()) continue;   // face 0 is the bundled UI font: a valid face
        // The glyphs of this run that belong to the line: clusters are ascending.
        size_t lo = 0, hi = run.glyphs.size();
        while (lo < run.glyphs.size() && run.glyphs[lo].cluster < range->first) ++lo;
        hi = lo;
        while (hi < run.glyphs.size() && run.glyphs[hi].cluster < range->end) ++hi;
        if (hi <= lo) continue;
        if (!haveBase) {
            lineBase = run.glyphs[lo].x;
            haveBase = true;
        }
        cairo_font_face_t* ff = cairoFaceFor(run.face);
        if (!ff) continue;
        cairo_matrix_t fm;
        cairo_matrix_init_scale(&fm, run.size, run.size);
        cairo_matrix_t ctm;
        cairo_get_matrix(cr, &ctm);
        cairo_scaled_font_t* sf = cairo_scaled_font_create(ff, &fm, &ctm, fontOptions());
        if (!sf) continue;
        cairo_set_scaled_font(cr, sf);
        cairo_scaled_font_destroy(sf);
        if (run.color.a > 0.0001f)
            cairo_set_source_rgba(cr, run.color.r, run.color.g, run.color.b, std::min(1.f, run.color.a));
        glyphs.clear();
        glyphs.reserve(hi - lo);
        for (size_t i = lo; i < hi; ++i) {
            cairo_glyph_t g;
            g.index = run.glyphs[i].gid;
            g.x = originX + (run.glyphs[i].x - lineBase);
            g.y = originY + run.glyphs[i].y;
            glyphs.push_back(g);
        }
        cairo_show_glyphs(cr, glyphs.data(), static_cast<int>(glyphs.size()));
    }
    cairo_restore(cr);
}

cairo_font_face_t* cairoFaceFor(int face) {
    if (face < 0 || static_cast<size_t>(face) >= g_faces.size()) return nullptr;
    return g_faces[static_cast<size_t>(face)]->cairo;
}

// ---- measuring ----------------------------------------------------------------------------------------------------

namespace {

const TextLayout::Line* lineAt(TextLayout* layout, uint32_t pos, size_t* index) {
    const auto& lines = layout->lines();
    if (lines.empty()) return nullptr;
    size_t i = 0;
    while (i + 1 < lines.size() && pos >= lines[i + 1].start) ++i;
    if (index) *index = i;
    return &lines[i];
}

// The text position after the grapheme cluster at `pos`.
uint32_t nextCluster(TextLayout* layout, uint32_t pos) {
    const uint32_t len = layout->length();
    if (pos >= len) return len;
    uint32_t d = layout->displayIndex(pos) + 1;
    while (d < layout->displayLength() && !layout->isCursorPosition(d)) ++d;
    return std::max(pos + 1, layout->positionAt(d));
}

} // namespace

TextMetrics textMetrics(TextLayout* layout) {
    TextMetrics m{};
    if (!layout) return m;
    const auto& lines = layout->lines();
    float left = 1e30f, width = 0, withSpace = 0;
    for (const auto& l : lines) {
        width = std::max(width, l.visible);
        withSpace = std::max(withSpace, l.width);
        left = std::min(left, l.x);
    }
    m.left = lines.empty() ? 0 : left;
    m.top = 0;
    m.width = width;
    m.widthIncludingTrailingWhitespace = withSpace;
    m.lineCount = static_cast<uint32_t>(std::max<size_t>(1, lines.size()));
    m.height = layout->lineHeight() * static_cast<float>(m.lineCount);
    m.layoutWidth = layout->GetMaxWidth();
    m.layoutHeight = layout->GetMaxHeight();
    return m;
}

std::vector<LineMetrics> lineMetrics(TextLayout* layout) {
    std::vector<LineMetrics> out;
    if (!layout) return out;
    for (const auto& l : layout->lines()) {
        LineMetrics m;
        m.length = l.end - l.start;
        m.newlineLength = l.newline;
        m.trailingWhitespaceLength = l.trailingSpace + l.newline;
        m.height = layout->lineHeight();
        m.baseline = layout->baseline();
        m.isTrimmed = l.trimmed;
        out.push_back(m);
    }
    return out;
}

HitTestMetrics hitTestPosition(TextLayout* layout, uint32_t pos, bool trailing, float* x, float* y) {
    HitTestMetrics m{};
    float px = 0, py = 0;
    size_t i = 0;
    if (const auto* l = layout ? lineAt(layout, std::min(pos, layout->length()), &i) : nullptr) {
        pos = std::min(pos, layout->length());
        const uint32_t d = layout->displayIndex(pos);
        const uint32_t next = nextCluster(layout, pos);
        const uint32_t dNext = layout->displayIndex(next);
        float lead = layout->xAt(d), trail = layout->xAt(dNext);
        if (pos >= layout->length() || pos >= l->end - l->newline) trail = lead;
        const float top = layout->lineHeight() * static_cast<float>(i);
        px = l->x + (trailing ? trail : lead);
        py = top;
        m.textPosition = pos;
        m.length = next - pos;
        m.left = l->x + std::min(lead, trail);
        m.width = std::abs(trail - lead);
        m.top = top;
        m.height = layout->lineHeight();
        m.isText = pos < l->end - l->newline;
    }
    if (x) *x = px;
    if (y) *y = py;
    return m;
}

HitTestMetrics hitTestPoint(TextLayout* layout, float x, float y, bool* trailing, bool* inside) {
    HitTestMetrics m{};
    bool tr = false, in = false;
    if (layout && !layout->lines().empty()) {
        const auto& lines = layout->lines();
        const float lh = std::max(0.001f, layout->lineHeight());
        const int n = static_cast<int>(lines.size());
        const int i = std::clamp(static_cast<int>(std::floor(y / lh)), 0, n - 1);
        const auto& l = lines[static_cast<size_t>(i)];
        const auto* range = static_cast<const TextLayout::Range*>(l.line);
        const float localX = x - l.x;
        // The display index whose cell holds localX.
        uint32_t d = range->first;
        while (d + 1 < range->end && layout->xAt(d + 1) <= localX) ++d;
        const float a = layout->xAt(d), b = layout->xAt(d + 1);
        const float mid = (a + b) * 0.5f;
        tr = localX > mid;
        in = localX >= -0.001f && y >= 0 && y < lh * static_cast<float>(n);
        float cx = 0;
        m = hitTestPosition(layout, layout->positionAt(d), false, &cx, nullptr);
        m.top = lh * static_cast<float>(i);
        m.isText = m.isText && in;
    }
    if (trailing) *trailing = tr;
    if (inside) *inside = in;
    return m;
}

std::vector<HitTestMetrics> hitTestRange(TextLayout* layout, uint32_t pos, uint32_t len, float originX, float originY) {
    std::vector<HitTestMetrics> boxes;
    if (!layout) return boxes;
    const uint32_t end = std::min(layout->length(), pos + len);
    pos = std::min(pos, layout->length());
    const auto& lines = layout->lines();
    for (size_t i = 0; i < lines.size(); ++i) {
        const auto& l = lines[i];
        const uint32_t a = std::max(pos, l.start), b = std::min(end, l.end);
        if (a > b || (a == b && !(len == 0 && a == pos))) continue;
        if (a == b && i + 1 < lines.size() && a == lines[i + 1].start && a != l.start) continue;
        const float top = originY + layout->lineHeight() * static_cast<float>(i);
        const uint32_t da = layout->displayIndex(a), db = layout->displayIndex(b);
        HitTestMetrics m{};
        m.textPosition = a;
        m.length = b - a;
        const float x0 = b > a ? layout->xAt(da) : layout->xAt(da);
        const float x1 = b > a ? layout->xAt(db) : x0;
        m.left = originX + l.x + x0;
        m.width = std::abs(x1 - x0);
        m.top = top;
        m.height = layout->lineHeight();
        m.isText = b > a;
        boxes.push_back(m);
    }
    return boxes;
}

void emphasizeRange(TextLayout* layout, uint32_t pos, uint32_t len, float weight, const Color& color) {
    if (layout && len > 0) layout->emphasize(pos, len, weight, color);
}

// ---- fonts --------------------------------------------------------------------------------------------------------

void Fonts::init() {
    if (!ensureFt()) return;
    loadEmbedded(L"fonts/BricolageGrotesque.ttf", "BricolageGrotesque.ttf");
    loadEmbedded(L"fonts/JetBrainsMono.ttf", "JetBrainsMono.ttf");
    if (g_faces.empty()) {
        // No embedded font (a build without assets): slot 0 becomes the first installed face, so that text still lays
        // out instead of dividing by nothing.
        ST_LOG_WARN("fonts", "no bundled font: falling back to an installed one");
        scanInstalled();
        auto slot = std::make_unique<FaceSlot>();
        for (const auto& [key, file] : g_installedFiles) {
            slot->path = file.first;
            slot->faceIndex = file.second;
            if (FT_New_Face(g_ft, slot->path.c_str(), slot->faceIndex, &slot->ft) == 0) break;
        }
        if (!slot->ft) return;
        slot->family = faceFamily(slot->ft);
        makeDerived(*slot);
        g_bundled = toWide(slot->family);
        g_faces.push_back(std::move(slot));
    }
    if (g_faces.size() > 0 && !g_faces[0]->family.empty()) g_bundled = toWide(g_faces[0]->family);
    g_display = g_bundled;
    if (g_faces.size() > 1 && !g_faces[1]->family.empty()) g_mono = toWide(g_faces[1]->family);
    ST_LOG_INFO("fonts", "UI font: {}, mono: {}", toUtf8(g_display), toUtf8(g_mono));
}

const wchar_t* Fonts::displayFamily() { return g_display.c_str(); }
const wchar_t* Fonts::monoFamily() { return g_mono.c_str(); }

std::wstring Fonts::segoeFamily() {
    static std::wstring cached;
    if (!cached.empty()) return cached;
    scanInstalled();
    for (const wchar_t* name : {L"Segoe UI", L"Tahoma", L"Microsoft Sans Serif", L"Arial"}) {
        if (g_installedFiles.count(lowerAscii(toUtf8(name)))) {
            cached = name;
            return cached;
        }
    }
    cached = g_installed.empty() ? std::wstring(L"Tahoma") : g_installed.front();
    return cached;
}

bool Fonts::usable(const std::wstring& family) {
    if (family.empty()) return false;
    const std::string key = lowerAscii(toUtf8(family));
    if (!g_faces.empty() && lowerAscii(g_faces[0]->family) == key) return true;
    scanInstalled();
    return g_installedFiles.count(key) != 0;
}

bool Fonts::setUiFamily(const std::wstring& family) {
    std::wstring next = g_bundled;
    bool ok = true;
    if (!family.empty() && family != g_bundled) {
        if (usable(family)) {
            next = family;
        } else {
            ST_LOG_WARN("fonts", "UI font \"{}\" is not installed or not usable: the bundled font stays",
                        toUtf8(family));
            ok = false;
        }
    }
    g_uiChoice = ok ? family : std::wstring{};
    if (next == g_display) return ok;
    g_display = std::move(next);
    ++g_fontGeneration;
    for (auto& [key, font] : g_hbFonts) hb_font_destroy(font);
    g_hbFonts.clear();
    ST_LOG_INFO("fonts", "UI font: {}", toUtf8(g_display));
    return ok;
}

const std::wstring& Fonts::uiFamily() { return g_uiChoice; }
uint64_t Fonts::generation() { return g_fontGeneration; }

const std::vector<std::wstring>& Fonts::installedFamilies() {
    scanInstalled();
    return g_installed;
}

ComPtr<TextLayout> makeFamilyLayout(std::wstring_view text, const std::wstring& family, float size, float weight,
                                    float maxWidth) {
    TextLayout::Params p;
    const int face = faceFor(family);
    p.maxWidth = maxWidth;
    p.maxHeight = size * 1.4f;
    // The family's own line height (DirectWrite's default spacing there).
    float ascent = size * 0.8f, descent = size * 0.2f;
    if (face >= 0 && static_cast<size_t>(face) < g_faces.size()) {
        FT_Face ft = g_faces[static_cast<size_t>(face)]->ft;
        if (ft && ft->units_per_EM > 0) {
            ascent = static_cast<float>(ft->ascender) * size / static_cast<float>(ft->units_per_EM);
            descent = -static_cast<float>(ft->descender) * size / static_cast<float>(ft->units_per_EM);
        }
    }
    p.lineHeight = std::max(1.f, ascent + descent);
    p.baseline = ascent;
    p.trims = true;
    p.size = size;
    p.weight = weight;
    p.opsz = 0;
    p.monoFace = face;
    p.tracking = 0;
    return adopt(new TextLayout(text, p));
}

ComPtr<TextLayout> makeLayout(std::wstring_view text, const TextStyle& style, float maxWidth, const TextOptions& opts,
                              float maxHeight) {
    const float lineH = style.size * style.lineHeight;
    float h = maxHeight;
    if (h <= 0) h = opts.wrap ? 100000.f : lineH;
    if (opts.wrap && opts.maxLines > 0) h = std::min(h, lineH * static_cast<float>(opts.maxLines) + 0.5f);

    std::wstring upper;
    if (style.uppercase) {
        upper = toUpperTr(text);
        text = upper;
    }
    const float opsz = style.mono ? 0.f : (style.opsz > 0 ? style.opsz : std::clamp(style.size, 12.f, 96.f));
    TextLayout::Params p;
    p.maxWidth = maxWidth;
    p.maxHeight = h;
    p.lineHeight = lineH;
    p.baseline = lineH * 0.8f;
    p.align = static_cast<int>(opts.align);
    p.wrap = opts.wrap;
    p.trims = opts.ellipsis;
    if (opts.wrap && h < 99999.f)
        p.maxLines = std::max(1, static_cast<int>(std::floor((h + 0.01f) / std::max(0.01f, lineH))));
    p.size = style.size;
    p.weight = style.weight;
    p.opsz = opsz;
    p.monoFace = faceFor(style.mono ? g_mono : g_display);
    p.tracking = style.tracking * style.size;
    return adopt(new TextLayout(text, p));
}

} // namespace st::gfx
