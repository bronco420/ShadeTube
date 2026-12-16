#include "gfx/ImageDecode.h"

// JPEG (libjpeg-turbo, with its DCT scaling for large pictures), PNG (libpng's simplified API) and WebP (libwebp, with
// its own downscaler) straight from the libraries, as on Linux; anything else (GIF, BMP, ICO, TIFF: radio station
// logos, an odd cover) through GDI+ (gdiplus.dll ships with Windows XP, no loader plugins involved), read from an
// IStream over the bytes. Then a separable Catmull-Rom resize, widened when it shrinks (WIC's high-quality cubic does
// the same), to the requested width.

#include <jpeglib.h>
#include <png.h>
#include <webp/decode.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <gdiplus.h>
#include <objidl.h>

#include <algorithm>
#include <cmath>
#include <csetjmp>
#include <cstring>
#include <stdexcept>

namespace st::gfx::detail {

namespace {

// ---- resize ----------------------------------------------------------------------------------------------------------

struct Taps {
    std::vector<int> first;       // first source index per destination index
    std::vector<int> count;       // taps per destination index
    std::vector<float> weights;   // count[i] weights, from offset[i]
    std::vector<size_t> offset;
};

float catmullRom(float x) {
    x = std::fabs(x);
    if (x < 1) return 1.5f * x * x * x - 2.5f * x * x + 1;
    if (x < 2) return -0.5f * x * x * x + 2.5f * x * x - 4 * x + 2;
    return 0;
}

Taps makeTaps(int src, int dst) {
    Taps t;
    const float scale = static_cast<float>(dst) / static_cast<float>(src);
    const float widen = scale < 1 ? 1 / scale : 1;   // shrinking: the kernel covers every source pixel
    const float support = 2 * widen;
    t.first.resize(dst);
    t.count.resize(dst);
    t.offset.resize(dst);
    for (int i = 0; i < dst; ++i) {
        const float center = (static_cast<float>(i) + 0.5f) / scale - 0.5f;
        const int lo = std::max(0, static_cast<int>(std::floor(center - support)) + 1);
        const int hi = std::min(src - 1, static_cast<int>(std::ceil(center + support)) - 1);
        t.first[i] = lo;
        t.offset[i] = t.weights.size();
        float sum = 0;
        for (int s = lo; s <= hi; ++s) {
            const float w = catmullRom((static_cast<float>(s) - center) / widen);
            t.weights.push_back(w);
            sum += w;
        }
        t.count[i] = hi - lo + 1;
        if (t.count[i] <= 0) {   // degenerate: nearest
            t.first[i] = std::clamp(static_cast<int>(std::lround(center)), 0, src - 1);
            t.count[i] = 1;
            t.weights.push_back(1);
            sum = 1;
        }
        if (sum != 0)
            for (int k = 0; k < t.count[i]; ++k) t.weights[t.offset[i] + k] /= sum;
    }
    return t;
}

// Premultiplied BGRA `src` (w x h) -> `tw` x `th`.
Decoded resize(const Decoded& src, uint32_t tw, uint32_t th) {
    const int w = static_cast<int>(src.width), h = static_cast<int>(src.height);
    const Taps tx = makeTaps(w, static_cast<int>(tw));
    const Taps ty = makeTaps(h, static_cast<int>(th));
    // Horizontal pass into floats (tw x h), then vertical into bytes.
    std::vector<float> mid(static_cast<size_t>(tw) * h * 4);
    for (int y = 0; y < h; ++y) {
        const uint8_t* row = src.pixels.data() + static_cast<size_t>(y) * src.stride;
        float* out = mid.data() + static_cast<size_t>(y) * tw * 4;
        for (uint32_t x = 0; x < tw; ++x) {
            float acc[4] = {0, 0, 0, 0};
            const float* wts = tx.weights.data() + tx.offset[x];
            const uint8_t* p = row + static_cast<size_t>(tx.first[x]) * 4;
            for (int k = 0; k < tx.count[x]; ++k, p += 4) {
                acc[0] += wts[k] * p[0];
                acc[1] += wts[k] * p[1];
                acc[2] += wts[k] * p[2];
                acc[3] += wts[k] * p[3];
            }
            std::memcpy(out + x * 4, acc, sizeof acc);
        }
    }
    Decoded d;
    d.width = tw;
    d.height = th;
    d.stride = tw * 4;
    d.pixels.resize(static_cast<size_t>(d.stride) * th);
    for (uint32_t y = 0; y < th; ++y) {
        uint8_t* out = d.pixels.data() + static_cast<size_t>(y) * d.stride;
        const float* wts = ty.weights.data() + ty.offset[y];
        for (uint32_t x = 0; x < tw; ++x) {
            float acc[4] = {0, 0, 0, 0};
            for (int k = 0; k < ty.count[y]; ++k) {
                const float* p = mid.data() + (static_cast<size_t>(ty.first[y] + k) * tw + x) * 4;
                acc[0] += wts[k] * p[0];
                acc[1] += wts[k] * p[1];
                acc[2] += wts[k] * p[2];
                acc[3] += wts[k] * p[3];
            }
            const float a = std::clamp(acc[3], 0.f, 255.f);
            out[x * 4 + 3] = static_cast<uint8_t>(a + 0.5f);
            for (int c = 0; c < 3; ++c)   // premultiplied: a color never exceeds its alpha
                out[x * 4 + c] = static_cast<uint8_t>(std::clamp(acc[c], 0.f, a) + 0.5f);
        }
    }
    return d;
}

Decoded fit(Decoded d, int targetWidth) {
    if (targetWidth > 0 && static_cast<int>(d.width) > targetWidth) {   // never upscale
        const uint32_t tw = static_cast<uint32_t>(targetWidth);
        const uint32_t th =
            std::max(1u, static_cast<uint32_t>(std::lround(static_cast<double>(d.height) * tw / d.width)));
        return resize(d, tw, th);
    }
    return d;
}

void premultiply(Decoded& d) {
    for (uint32_t y = 0; y < d.height; ++y) {
        uint8_t* p = d.pixels.data() + static_cast<size_t>(y) * d.stride;
        for (uint32_t x = 0; x < d.width; ++x, p += 4) {
            const unsigned a = p[3];
            if (a == 255) continue;
            p[0] = static_cast<uint8_t>((p[0] * a + 127) / 255);
            p[1] = static_cast<uint8_t>((p[1] * a + 127) / 255);
            p[2] = static_cast<uint8_t>((p[2] * a + 127) / 255);
        }
    }
}

void checkSize(uint64_t w, uint64_t h, uint64_t maxPixels) {
    if (!w || !h) throw std::runtime_error("empty image");
    if (w * h > maxPixels) throw std::runtime_error("image too large");
}

// ---- JPEG ------------------------------------------------------------------------------------------------------------

struct JpegError {
    jpeg_error_mgr mgr;
    std::jmp_buf jump;
};

void jpegExit(j_common_ptr info) { std::longjmp(reinterpret_cast<JpegError*>(info->err)->jump, 1); }
void jpegMessage(j_common_ptr) {}

Decoded decodeJpeg(const std::string& bytes, int targetWidth, uint64_t maxPixels) {
    jpeg_decompress_struct info{};
    JpegError err{};
    info.err = jpeg_std_error(&err.mgr);
    err.mgr.error_exit = &jpegExit;
    err.mgr.output_message = &jpegMessage;
    Decoded d;
    if (setjmp(err.jump)) {
        jpeg_destroy_decompress(&info);
        throw std::runtime_error("JPEG decode");
    }
    jpeg_create_decompress(&info);
    jpeg_mem_src(&info, reinterpret_cast<const unsigned char*>(bytes.data()), static_cast<unsigned long>(bytes.size()));
    jpeg_read_header(&info, TRUE);
    checkSize(info.image_width, info.image_height, maxPixels);
    // The DCT scales by 1/2, 1/4, 1/8 nearly for free; keep at least the target width for the final filter.
    unsigned denom = 1;
    while (denom < 8 && targetWidth > 0 && info.image_width / (denom * 2) >= static_cast<unsigned>(targetWidth)) denom *= 2;
    info.scale_num = 1;
    info.scale_denom = denom;
    const bool cmyk = info.jpeg_color_space == JCS_CMYK || info.jpeg_color_space == JCS_YCCK;
    info.out_color_space = cmyk ? JCS_CMYK : JCS_EXT_BGRA;
    info.dct_method = JDCT_ISLOW;
    jpeg_start_decompress(&info);
    d.width = info.output_width;
    d.height = info.output_height;
    d.stride = d.width * 4;
    d.pixels.resize(static_cast<size_t>(d.stride) * d.height);
    while (info.output_scanline < info.output_height) {
        JSAMPROW row = d.pixels.data() + static_cast<size_t>(info.output_scanline) * d.stride;
        jpeg_read_scanlines(&info, &row, 1);
    }
    const bool adobeInverted = cmyk && info.saw_Adobe_marker;
    jpeg_finish_decompress(&info);
    jpeg_destroy_decompress(&info);
    if (cmyk) {   // C, M, Y, K -> B, G, R, 255 (Adobe writes them inverted)
        for (size_t i = 0; i + 3 < d.pixels.size(); i += 4) {
            unsigned c = d.pixels[i], m = d.pixels[i + 1], y = d.pixels[i + 2], k = d.pixels[i + 3];
            if (!adobeInverted) {
                c = 255 - c;
                m = 255 - m;
                y = 255 - y;
                k = 255 - k;
            }
            d.pixels[i] = static_cast<uint8_t>(y * k / 255);
            d.pixels[i + 1] = static_cast<uint8_t>(m * k / 255);
            d.pixels[i + 2] = static_cast<uint8_t>(c * k / 255);
            d.pixels[i + 3] = 255;
        }
    }
    return fit(std::move(d), targetWidth);
}

// ---- PNG -------------------------------------------------------------------------------------------------------------

Decoded decodePng(const std::string& bytes, int targetWidth, uint64_t maxPixels) {
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_memory(&image, bytes.data(), bytes.size())) throw std::runtime_error("PNG header");
    if (image.width == 0 || image.height == 0 ||
        static_cast<uint64_t>(image.width) * image.height > maxPixels) {
        png_image_free(&image);
        checkSize(image.width, image.height, maxPixels);
    }
    image.format = PNG_FORMAT_BGRA;
    Decoded d;
    d.width = image.width;
    d.height = image.height;
    d.stride = d.width * 4;
    d.pixels.resize(static_cast<size_t>(d.stride) * d.height);
    if (!png_image_finish_read(&image, nullptr, d.pixels.data(), static_cast<png_int_32>(d.stride), nullptr)) {
        png_image_free(&image);
        throw std::runtime_error("PNG decode");
    }
    premultiply(d);
    return fit(std::move(d), targetWidth);
}

// ---- WebP ------------------------------------------------------------------------------------------------------------

Decoded decodeWebp(const std::string& bytes, int targetWidth, uint64_t maxPixels) {
    WebPDecoderConfig config;
    if (!WebPInitDecoderConfig(&config)) throw std::runtime_error("WebP init");
    const auto* data = reinterpret_cast<const uint8_t*>(bytes.data());
    if (WebPGetFeatures(data, bytes.size(), &config.input) != VP8_STATUS_OK) throw std::runtime_error("WebP header");
    const int w = config.input.width, h = config.input.height;
    checkSize(static_cast<uint64_t>(w), static_cast<uint64_t>(h), maxPixels);
    Decoded d;
    d.width = static_cast<uint32_t>(w);
    d.height = static_cast<uint32_t>(h);
    if (targetWidth > 0 && w > targetWidth) {   // libwebp's own area downscaler
        config.options.use_scaling = 1;
        config.options.scaled_width = targetWidth;
        config.options.scaled_height = std::max(1, static_cast<int>(std::lround(static_cast<double>(h) * targetWidth / w)));
        d.width = static_cast<uint32_t>(config.options.scaled_width);
        d.height = static_cast<uint32_t>(config.options.scaled_height);
    }
    d.stride = d.width * 4;
    d.pixels.resize(static_cast<size_t>(d.stride) * d.height);
    config.output.colorspace = MODE_bgrA;   // premultiplied
    config.output.is_external_memory = 1;
    config.output.u.RGBA.rgba = d.pixels.data();
    config.output.u.RGBA.stride = static_cast<int>(d.stride);
    config.output.u.RGBA.size = d.pixels.size();
    const VP8StatusCode status = WebPDecode(data, bytes.size(), &config);
    WebPFreeDecBuffer(&config.output);
    if (status != VP8_STATUS_OK) throw std::runtime_error("WebP decode");
    return d;
}

// ---- GDI+ (GIF, BMP, ICO, TIFF) ---------------------------------------------------------------------------------------

// The bytes as an IStream, so that GDI+ reads them without a temporary file.
class MemStream final : public IStream {
public:
    explicit MemStream(const std::string& bytes) : bytes_(bytes) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IStream) || iid == __uuidof(ISequentialStream)) {
            *out = static_cast<IStream*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refs_;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE Read(void* pv, ULONG cb, ULONG* read) override {
        const size_t left = pos_ < bytes_.size() ? bytes_.size() - pos_ : 0;
        const size_t n = std::min<size_t>(cb, left);
        if (n) std::memcpy(pv, bytes_.data() + pos_, n);
        pos_ += n;
        if (read) *read = static_cast<ULONG>(n);
        return n == cb ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Write(const void*, ULONG, ULONG*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER* newPos) override {
        LONG64 base = 0;
        if (origin == STREAM_SEEK_SET) base = 0;
        else if (origin == STREAM_SEEK_CUR) base = static_cast<LONG64>(pos_);
        else if (origin == STREAM_SEEK_END) base = static_cast<LONG64>(bytes_.size());
        else return STG_E_INVALIDFUNCTION;
        const LONG64 target = base + move.QuadPart;
        if (target < 0) return STG_E_INVALIDFUNCTION;
        pos_ = static_cast<size_t>(target);
        if (newPos) newPos->QuadPart = pos_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE CopyTo(IStream*, ULARGE_INTEGER, ULARGE_INTEGER*, ULARGE_INTEGER*) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Commit(DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Revert() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Stat(STATSTG* st, DWORD) override {
        if (!st) return E_POINTER;
        std::memset(st, 0, sizeof *st);
        st->type = STGTY_STREAM;
        st->cbSize.QuadPart = bytes_.size();
        st->grfMode = STGM_READ;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Clone(IStream**) override { return E_NOTIMPL; }

private:
    ~MemStream() = default;
    const std::string& bytes_;
    size_t pos_ = 0;
    ULONG refs_ = 1;
};

void ensureGdiplus() {
    static bool started = [] {
        Gdiplus::GdiplusStartupInput input;
        ULONG_PTR token = 0;
        return Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok;   // never shut down: the process ends
    }();
    (void)started;
}

Decoded decodeGdiplus(const std::string& bytes, int targetWidth, uint64_t maxPixels) {
    ensureGdiplus();
    auto* stream = new MemStream(bytes);
    Gdiplus::Bitmap bmp(stream, FALSE);
    stream->Release();
    if (bmp.GetLastStatus() != Gdiplus::Ok) throw std::runtime_error("unsupported image format");
    const int w = static_cast<int>(bmp.GetWidth()), h = static_cast<int>(bmp.GetHeight());
    checkSize(static_cast<uint64_t>(w), static_cast<uint64_t>(h), maxPixels);
    Decoded d;
    d.width = static_cast<uint32_t>(w);
    d.height = static_cast<uint32_t>(h);
    d.stride = d.width * 4;
    d.pixels.resize(static_cast<size_t>(d.stride) * d.height);
    Gdiplus::Rect rect(0, 0, w, h);
    Gdiplus::BitmapData data{};
    if (bmp.LockBits(&rect, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &data) != Gdiplus::Ok)
        throw std::runtime_error("unsupported image format");
    for (int y = 0; y < h; ++y)
        std::memcpy(d.pixels.data() + static_cast<size_t>(y) * d.stride,
                    static_cast<const uint8_t*>(data.Scan0) + static_cast<size_t>(y) * data.Stride,
                    static_cast<size_t>(d.stride));
    bmp.UnlockBits(&data);
    premultiply(d);
    return fit(std::move(d), targetWidth);
}

} // namespace

Decoded decodeImage(const std::string& bytes, int targetWidth, uint64_t maxPixels) {
    const auto* b = reinterpret_cast<const unsigned char*>(bytes.data());
    const size_t n = bytes.size();
    if (n >= 3 && b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF) return decodeJpeg(bytes, targetWidth, maxPixels);
    if (n >= 8 && std::memcmp(b, "\x89PNG\r\n\x1a\n", 8) == 0) return decodePng(bytes, targetWidth, maxPixels);
    if (n >= 12 && std::memcmp(b, "RIFF", 4) == 0 && std::memcmp(b + 8, "WEBP", 4) == 0)
        return decodeWebp(bytes, targetWidth, maxPixels);
    return decodeGdiplus(bytes, targetWidth, maxPixels);
}

} // namespace st::gfx::detail
