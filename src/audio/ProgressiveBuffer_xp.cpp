// ProgressiveBuffer on Windows XP: libcurl range requests and file mappings (see ProgressiveBuffer.h).
//
// The same design as ProgressiveBuffer_linux.cpp - one easy handle per range request in a multi handle, driven on the
// download thread, byte ranges published to the readers as they arrive - with two Windows differences: the backing
// store is a memory-mapped temporary file as in ProgressiveBuffer_win.cpp (CreateFileMapping; FILE_ATTRIBUTE_TEMPORARY
// keeps it in the cache while there is room, FILE_FLAG_DELETE_ON_CLOSE removes it), and the cancel / restart events are
// Win32 event HANDLEs instead of eventfds, so curl_multi_poll() is given no descriptor to watch: it waits on its own
// sockets for a moment, then the events are checked (PlatForm::wait with a zero timeout). At most 50 ms of latency on
// a cancel / seek, on a 1 MB range request stream.
#include "audio/ProgressiveBuffer.h"

#include "audio/CurlCommon.h"
#include "audio/Platform.h"
#include "core/Log.h"
#include "core/Proxy.h"
#include "core/Utf.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstring>
#include <format>
#include <memory>
#include <mutex>

#include <curl/curl.h>

namespace st::audio {

namespace {

constexpr int64_t kChunk = 1 << 20;   // bytes per range request (as in ProgressiveBuffer.cpp)

constexpr char kUserAgent[] =
    "Mozilla/5.0 (Windows NT 5.1) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/128.0 Safari/537.36 ShadeTube/0.1";

// googlevideo: `&range=a-b` query parameter (what YouTube's own players use).
std::string withRangeParam(const std::string& url, int64_t first, int64_t last) {
    const auto q = url.find('?');
    std::string out = q == std::string::npos ? url + "?" : url.substr(0, q + 1);
    bool any = false;
    if (q != std::string::npos) {
        size_t pos = q + 1;
        while (pos <= url.size()) {
            size_t amp = url.find('&', pos);
            if (amp == std::string::npos) amp = url.size();
            const std::string param = url.substr(pos, amp - pos);
            if (!param.empty() && param.rfind("range=", 0) != 0) {
                if (any) out.push_back('&');
                out += param;
                any = true;
            }
            pos = amp + 1;
        }
    }
    if (any) out.push_back('&');
    out += "range=" + std::to_string(first) + "-" + std::to_string(last);
    return out;
}

std::string hostOf(const std::string& url) {
    size_t a = url.find("://");
    a = a == std::string::npos ? 0 : a + 3;
    size_t b = url.find_first_of("/?#", a);
    std::string host = url.substr(a, b == std::string::npos ? std::string::npos : b - a);
    if (const auto at = host.rfind('@'); at != std::string::npos) host.erase(0, at + 1);
    return host;
}

int64_t toInt(std::string_view s) {
    int64_t v = -1;
    while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
    std::from_chars(s.data(), s.data() + s.size(), v);
    return v;
}
// Copies out of a mapped view. Unlike ProgressiveBuffer_win.cpp this does not catch an in-page error: the only view is
// a temporary file on the system disk, and clang has no __try/__except for MinGW targets (the mapping is never a
// network share). A write error there fails the request, not the copy.
bool guardedCopy(void* dst, const void* src, size_t n) {
    std::memcpy(dst, src, n);
    return true;
}

std::wstring temporaryPath() {
    static std::atomic<uint32_t> counter{0};
    wchar_t dir[MAX_PATH + 1] = {};
    const DWORD n = GetTempPathW(MAX_PATH, dir);
    if (n == 0 || n > MAX_PATH) return {};
    return std::format(L"{}ShadeTube-stream-{}-{}.tmp", dir, GetCurrentProcessId(), counter.fetch_add(1));
}

} // namespace

struct ProgressiveBuffer::HttpState {
    std::string url;
    std::string userAgent;
    bool secure = false;
    bool googlevideo = false;
    uint64_t proxyGeneration = 0;   // the app-wide proxy setting the requests are made with (core/Proxy)

    HttpState() = default;
    HttpState(const HttpState&) = delete;
    HttpState& operator=(const HttpState&) = delete;
    bool stale() const { return proxyGeneration != proxy::generation(); }
};

bool ProgressiveBuffer::stale(const HttpState& http) { return http.stale(); }
bool ProgressiveBuffer::copyMapped(void* dst, const uint8_t* src, size_t n) { return guardedCopy(dst, src, n); }

std::shared_ptr<ProgressiveBuffer::HttpState> ProgressiveBuffer::connect() {
    curl::ensureInit();
    if (!url_.starts_with("http://") && !url_.starts_with("https://")) {
        fail("invalid URL", true);
        return nullptr;
    }
    auto http = std::make_shared<HttpState>();
    http->url = url_;
    http->secure = url_.starts_with("https://");
    http->googlevideo = hostOf(url_).find("googlevideo.com") != std::string::npos;
    // Track hands the podcast client's User-Agent over as bytes widened to wchar_t (Track.cpp toWideUa).
    if (!userAgent_.empty()) {
        for (const wchar_t c : userAgent_) http->userAgent.push_back(static_cast<char>(c));
    } else {
        http->userAgent = kUserAgent;
    }
    http->proxyGeneration = proxy::generation();
    return http;
}

// ---- backing store ------------------------------------------------------------------------------------------------

void ProgressiveBuffer::unmap() {
    if (mapped_ && data_) UnmapViewOfFile(data_);
    if (mapping_) CloseHandle(static_cast<HANDLE>(mapping_));
    if (file_) CloseHandle(static_cast<HANDLE>(file_));
    mapping_ = file_ = nullptr;
    mapped_ = false;
}

bool ProgressiveBuffer::mapTemporary(int64_t length) {
    const std::wstring path = temporaryPath();
    if (path.empty()) return false;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    size.QuadPart = length;
    HANDLE mapping = nullptr;
    void* view = nullptr;
    if (SetFilePointerEx(file, size, nullptr, FILE_BEGIN) && SetEndOfFile(file)) {
        mapping = CreateFileMappingW(file, nullptr, PAGE_READWRITE, size.HighPart, size.LowPart, nullptr);
        if (mapping) view = MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, static_cast<SIZE_T>(length));
    }
    if (!view) {
        ST_LOG_WARN("audio", "temporary file mapping failed (error {}): buffering in memory", GetLastError());
        if (mapping) CloseHandle(mapping);
        CloseHandle(file);   // deleted on close
        return false;
    }
    std::lock_guard lock(mutex_);
    file_ = file;
    mapping_ = mapping;
    data_ = static_cast<uint8_t*>(view);
    mapped_ = true;
    allocated_ = length;
    length_.store(length, std::memory_order_release);
    if (memCounter_) memCounter_->fetch_add(length);
    counted_ = true;
    ST_LOG_DEBUG("audio", "stream ({} KB) buffered in a temporary file", length >> 10);
    cv_.notify_all();
    return true;
}

bool ProgressiveBuffer::mapLocal(void* file, int64_t length) {
    if (length <= 0) return false;
    HANDLE mapping = CreateFileMappingW(static_cast<HANDLE>(file), nullptr, PAGE_READONLY, 0, 0, nullptr);
    void* view = mapping ? MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0) : nullptr;
    if (!view) {
        if (mapping) CloseHandle(mapping);
        return false;
    }
    std::lock_guard lock(mutex_);
    file_ = file;
    mapping_ = mapping;
    data_ = static_cast<uint8_t*>(const_cast<void*>(view));
    mapped_ = true;
    allocated_ = length;
    length_.store(length, std::memory_order_release);
    addRangeLocked(0, length);
    downloaded_.store(length);
    cv_.notify_all();
    return true;
}

void ProgressiveBuffer::runLocal() {
    // Shared for deletion too: a synced or downloaded file may be removed while it plays (the mapping stays valid).
    HANDLE file = CreateFileW(localPath_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        fail("cannot open " + toUtf8(localPath_), false);
        return;
    }
    LARGE_INTEGER size{};
    GetFileSizeEx(file, &size);
    // The file cache holds the pages: no copy, no private memory (and instant availability).
    if (mapLocal(file, size.QuadPart)) return;
    if (allocate(size.QuadPart)) {
        int64_t pos = 0;
        while (pos < size.QuadPart && !cancelled_.load()) {
            const DWORD want = static_cast<DWORD>(std::min<int64_t>(kChunk, size.QuadPart - pos));
            DWORD got = 0;
            if (!ReadFile(file, data_ + pos, want, &got, nullptr) || got == 0) {
                fail("read error: " + toUtf8(localPath_), false);
                break;
            }
            {
                std::lock_guard lock(mutex_);
                addRangeLocked(pos, pos + got);
            }
            pos += got;
            downloaded_.store(pos);
            cv_.notify_all();
        }
    }
    CloseHandle(file);
}

// ---- requests -----------------------------------------------------------------------------------------------------

ProgressiveBuffer::Fetch ProgressiveBuffer::fetch(HttpState& http, int64_t start, int64_t end, bool side, int64_t& got,
                                                  std::string& error) {
    got = 0;
    if (http.stale()) return Fetch::Restart;   // the caller reconnects for the new proxy setting
    const bool probe = end < 0;
    const bool useParam = http.googlevideo && !probe;
    const std::string url = useParam ? withRangeParam(http.url, start, end - 1) : http.url;

    struct Ctx {
        ProgressiveBuffer* self;
        HttpState* http;
        CURL* easy;
        bool side, probe, useParam;
        int64_t start, end;
        int64_t pos = 0, limit = 0;
        int64_t got = 0;
        bool checked = false;     // status / length evaluated (first body byte, or the end of the transfer)
        bool stopped = false;     // the write callback ended the transfer: `result` says why
        Fetch result = Fetch::Ok;
        std::string error;
        std::string contentRange, contentLength;
        bool (*check)(Ctx&) = nullptr;
    } ctx{this, &http, nullptr, side, probe, useParam, start, end};
    ctx.pos = start;

    CURL* easy = curl_easy_init();
    if (!easy) {
        error = "curl_easy_init failed";
        return Fetch::Retry;
    }
    ctx.easy = easy;
    char errorBuffer[CURL_ERROR_SIZE] = {};
    curl::prepare(easy, url);   // the shared pool: the main and the tail request (and the next song) reuse connections
    curl::setCommon(easy, http.userAgent, 10, 15, true, http.secure);
    curl_easy_setopt(easy, CURLOPT_ERRORBUFFER, errorBuffer);
    curl_easy_setopt(easy, CURLOPT_BUFFERSIZE, 64L * 1024);
    curl_slist* headers = nullptr;
    if (!useParam) {
        const int64_t last = probe ? start + kChunk - 1 : end - 1;
        headers = curl_slist_append(headers, std::format("Range: bytes={}-{}", start, last).c_str());
        curl_easy_setopt(easy, CURLOPT_HTTPHEADER, headers);
    }

    // Status and length, once: the first body byte or the end of the transfer. false = stop (ctx.result says how).
    auto check = [](Ctx& c) -> bool {
        c.checked = true;
        long status = 0;
        curl_easy_getinfo(c.easy, CURLINFO_RESPONSE_CODE, &status);
        ProgressiveBuffer& b = *c.self;
        if (status == 403 || status == 404 || status == 410) {
            c.error = std::format("HTTP {} (stream URL expired?)", status);
            b.expired_.store(true);
            c.result = Fetch::Fatal;
            return false;
        }
        if (status != 200 && status != 206) {
            c.error = std::format("HTTP {}", status);
            c.result = status == 416 ? Fetch::Fatal : Fetch::Retry;
            return false;
        }
        const bool wholeBody = status == 200 && !c.useParam;   // server ignored the Range header
        if (wholeBody && c.start > 0) {
            c.error = "server does not support range requests";
            c.result = Fetch::Fatal;
            return false;
        }
        if (b.allocated_ <= 0) {   // probe: learn the total length (only this thread writes allocated_)
            int64_t total = -1;
            if (const auto slash = c.contentRange.rfind('/'); status == 206 && slash != std::string::npos)
                total = toInt(std::string_view(c.contentRange).substr(slash + 1));
            if (total <= 0) total = toInt(c.contentLength);
            if (total <= 0) {
                c.error = "unknown content length";
                c.result = Fetch::Fatal;
                return false;
            }
            if (!b.allocate(total)) {
                c.result = Fetch::Cancelled;   // fail() already recorded the reason
                return false;
            }
        }
        c.limit = wholeBody ? b.allocated_ : std::min(c.probe ? c.start + kChunk : c.end, b.allocated_);
        return true;
    };

    curl_easy_setopt(easy, CURLOPT_HEADERDATA, &ctx);
    // (Named first: curl_easy_setopt is a macro, and a lambda's commas would split its arguments.)
    curl_write_callback onHeader = [](char* data, size_t size, size_t count, void* user) -> size_t {
        auto& c = *static_cast<Ctx*>(user);
        const size_t n = size * count;
        if (n >= 5 && std::memcmp(data, "HTTP/", 5) == 0) {   // a new response (redirects): its own headers
            c.contentRange.clear();
            c.contentLength.clear();
        }
        std::string name, value;
        if (curl::parseHeader(data, n, name, value)) {
            if (name == "content-range") c.contentRange = value;
            else if (name == "content-length") c.contentLength = value;
        }
        return n;
    };
    curl_easy_setopt(easy, CURLOPT_HEADERFUNCTION, onHeader);
    ctx.check = check;
    curl_easy_setopt(easy, CURLOPT_WRITEDATA, &ctx);
    curl_write_callback onBody = [](char* data, size_t size, size_t count, void* user) -> size_t {
        auto& c = *static_cast<Ctx*>(user);
        ProgressiveBuffer& b = *c.self;
        const size_t n = size * count;
        auto stop = [&](Fetch r) -> size_t {
            c.stopped = true;
            c.result = r;
            return 0;   // aborts the transfer (CURLE_WRITE_ERROR)
        };
        if (!c.checked && !c.check(c)) {
            c.stopped = true;
            return 0;
        }
        if (c.http->stale()) return stop(Fetch::Restart);   // never another byte the old way
        size_t done = 0;
        while (done < n) {
            int64_t limit;
            {
                std::lock_guard lock(b.mutex_);
                if (!c.side && b.restart_) return stop(Fetch::Restart);
                // Never overwrite published bytes (readers may be copying them right now).
                limit = std::min(c.limit, b.nextRangeStartLocked(c.pos));
            }
            if (c.pos >= limit) return stop(Fetch::Ok);   // reached downloaded data or the end of the range
            const size_t k = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(n - done), limit - c.pos));
            std::memcpy(b.data_ + c.pos, data + done, k);
            {
                std::lock_guard lock(b.mutex_);
                b.addRangeLocked(c.pos, c.pos + static_cast<int64_t>(k));
                if (!c.side) b.reqPos_ = c.pos + static_cast<int64_t>(k);
            }
            c.pos += static_cast<int64_t>(k);
            c.got += static_cast<int64_t>(k);
            b.downloaded_.fetch_add(static_cast<int64_t>(k));
            b.cv_.notify_all();
            done += k;
            if (b.cancelled_.load()) return stop(Fetch::Cancelled);
        }
        return n;
    };
    curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, onBody);

    CURLM* multi = curl_multi_init();
    curl_multi_add_handle(multi, easy);
    Fetch result = Fetch::Ok;
    bool finished = false;
    CURLcode code = CURLE_OK;
    while (!finished) {
        int running = 0;
        if (curl_multi_perform(multi, &running) != CURLM_OK) {
            code = CURLE_RECV_ERROR;
            break;
        }
        int left = 0;
        while (CURLMsg* m = curl_multi_info_read(multi, &left)) {
            if (m->msg == CURLMSG_DONE) {
                code = m->data.result;
                finished = true;
                curl::report(m->easy_handle, code);
            }
        }
        if (finished || ctx.stopped) break;
        if (http.stale()) {
            result = Fetch::Restart;
            ctx.stopped = true;
            ctx.result = result;
            break;
        }
        // An event HANDLE is not a descriptor: wait on the sockets for a moment, then look at the events (auto-reset, so
        // plat::wait consumes the attention one, as plat::consumeEvent does on Linux).
        curl_multi_poll(multi, nullptr, 0, 50, nullptr);
        if (cancelled_.load()) {
            ctx.stopped = true;
            ctx.result = Fetch::Cancelled;
            break;
        }
        if (!side && plat::wait(attention_, 0) == 0) {
            std::lock_guard lock(mutex_);
            if (restart_) {
                ctx.stopped = true;
                ctx.result = Fetch::Restart;
                break;
            }
        }
    }
    curl_multi_remove_handle(multi, easy);
    curl_multi_cleanup(multi);

    if (ctx.stopped) {
        result = ctx.result;
        if (result == Fetch::Retry || result == Fetch::Fatal) error = ctx.error;
    } else if (code != CURLE_OK) {
        error = curl::error("download", code, errorBuffer);
        result = Fetch::Retry;
    } else if (!ctx.checked && !check(ctx)) {   // an answer without a body (an error status, or nothing at all)
        result = ctx.result;
        error = ctx.error;
    } else {
        // Ended normally: everything up to the next downloaded range (or the end) must be here.
        int64_t limit;
        {
            std::lock_guard lock(mutex_);
            limit = std::min(ctx.limit, nextRangeStartLocked(ctx.pos));
        }
        if (ctx.pos < limit) {
            error = "connection closed early";
            result = Fetch::Retry;
        }
    }
    got = ctx.got;
    curl_easy_cleanup(easy);
    if (headers) curl_slist_free_all(headers);
    return result;
}

} // namespace st::audio