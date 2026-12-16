// core/Proxy on Windows XP SP2: libcurl does HTTP (CONNECT, Basic) and SOCKS5 (socks5h) proxies itself,
// so there is no WinHTTP bridge; System mode reads the user's IE/WinINET proxy registry setting.
#include "core/Proxy.h"

#include "core/Http.h"
#include "core/Log.h"
#include "core/ProxyInternal.h"
#include "core/Utf.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <curl/curl.h>

#include <chrono>
#include <format>
#include <mutex>

namespace st::proxy {

namespace {

using detail::kTag;
using Clock = std::chrono::steady_clock;

constexpr char kUnavailable[] = "http://shadetube-proxy-unavailable.invalid:9";

constexpr char kLocalNoProxy[] =
    "localhost,.localhost,.local,.lan,.home.arpa,.internal,.localdomain,"
    "127.0.0.0/8,10.0.0.0/8,172.16.0.0/12,192.168.0.0/16,169.254.0.0/16,100.64.0.0/10,0.0.0.0/8,"
    "::1,fc00::/7,fe80::/10";

std::string hostOf(std::string_view url) {
    const size_t scheme = url.find("://");
    if (scheme == std::string_view::npos) return {};
    std::string_view rest = url.substr(scheme + 3);
    rest = rest.substr(0, rest.find_first_of("/?#"));
    if (const size_t at = rest.rfind('@'); at != std::string_view::npos) rest = rest.substr(at + 1);
    if (rest.starts_with("[")) return std::string(rest.substr(1, rest.find(']') - 1));
    return std::string(rest.substr(0, rest.find(':')));
}

std::string named(const Config& c) {
    if (!c.usable()) return kUnavailable;
    std::string url = c.mode == Mode::Http ? "http://" : "socks5h://";
    if (!c.user.empty()) url += http::urlEncode(c.user) + ":" + http::urlEncode(c.password) + "@";
    url += authority(Target{c.host, c.port});
    return url;
}

std::string windowsIeProxy() {
    static std::mutex m;
    static std::string cached;
    static Clock::time_point readAt{};
    std::lock_guard lock(m);
    if (readAt != Clock::time_point{} && Clock::now() - readAt < std::chrono::seconds(5)) return cached;
    readAt = Clock::now();
    cached.clear();
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings", 0, KEY_READ, &key) != ERROR_SUCCESS)
        return cached;
    DWORD enabled = 0, sz = sizeof enabled, type = 0;
    if (RegQueryValueExW(key, L"ProxyEnable", nullptr, &type, reinterpret_cast<BYTE*>(&enabled), &sz) == ERROR_SUCCESS && enabled) {
        wchar_t buf[1024]{};
        DWORD bsz = sizeof buf;
        if (RegQueryValueExW(key, L"ProxyServer", nullptr, &type, reinterpret_cast<BYTE*>(buf), &bsz) == ERROR_SUCCESS && buf[0]) {
            std::string s = toUtf8(buf);
            // Can be "host:port" or "http=h:p;https=h:p;socks=h:p"
            if (s.find('=') == std::string::npos) {
                cached = s.find("://") == std::string::npos ? "http://" + s : s;
            } else {
                for (const char* prefix : {"https=", "http=", "socks="}) {
                    const auto p = s.find(prefix);
                    if (p != std::string::npos) {
                        const auto start = p + std::strlen(prefix);
                        const auto end = s.find(';', start);
                        std::string v = s.substr(start, end == std::string::npos ? std::string::npos : end - start);
                        if (!v.empty()) {
                            cached = std::string(prefix) == "socks=" ? "socks5h://" + v : "http://" + v;
                            break;
                        }
                    }
                }
            }
        }
    }
    RegCloseKey(key);
    return cached;
}

bool envProxySet() {
    for (const char* v : {"http_proxy", "HTTP_PROXY", "https_proxy", "HTTPS_PROXY", "all_proxy", "ALL_PROXY"})
        if (const char* s = std::getenv(v); s && *s) return true;
    return false;
}

Problem classify(CURL* h, CURLcode code, const Config& c, bool& worked, std::string& why) {
    worked = false;
    if (code == CURLE_ABORTED_BY_CALLBACK) return Problem::None;
    if (!c.usable()) {
        why = "no proxy address";
        return Problem::Unusable;
    }
    long connectCode = 0, status = 0;
    curl_easy_getinfo(h, CURLINFO_HTTP_CONNECTCODE, &connectCode);
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
    const auto auth = [&] { return c.user.empty() ? Problem::AuthRequired : Problem::AuthFailed; };
    if (c.mode == Mode::Http) {
        if (connectCode == 407 || (connectCode == 0 && status == 407)) {
            why = "407 Proxy Authentication Required";
            return auth();
        }
        if (connectCode >= 300) {
            why = std::format("CONNECT answered {}", connectCode);
            return Problem::Refused;
        }
    }
    curl_off_t pretransfer = 0;
    curl_easy_getinfo(h, CURLINFO_PRETRANSFER_TIME_T, &pretransfer);
    const bool forwarded = c.mode == Mode::Http && connectCode == 0;
    if (code == CURLE_OK || (pretransfer > 0 && !(forwarded && status == 0))) {
        worked = true;
        return Problem::None;
    }
    why = curl_easy_strerror(code);
    switch (code) {
    case CURLE_COULDNT_RESOLVE_PROXY: return Problem::NameNotFound;
    case CURLE_COULDNT_CONNECT: return Problem::Unreachable;
    case CURLE_OPERATION_TIMEDOUT: return Problem::Timeout;
    case CURLE_COULDNT_RESOLVE_HOST: return Problem::Refused;
    case CURLE_PROXY: {
        long px = 0;
        curl_easy_getinfo(h, CURLINFO_PROXY_ERROR, &px);
        switch (static_cast<CURLproxycode>(px)) {
        case CURLPX_USER_REJECTED:
            why = "user name or password refused";
            return Problem::AuthFailed;
        case CURLPX_NO_AUTH:
            why = c.user.empty() ? "the proxy wants a user name and password" : "no authentication method in common";
            return c.user.empty() ? Problem::AuthRequired : Problem::Protocol;
        case CURLPX_REPLY_CONNECTION_REFUSED:
        case CURLPX_REPLY_GENERAL_SERVER_FAILURE:
        case CURLPX_REPLY_HOST_UNREACHABLE:
        case CURLPX_REPLY_NETWORK_UNREACHABLE:
        case CURLPX_REPLY_NOT_ALLOWED:
        case CURLPX_REPLY_TTL_EXPIRED:
        case CURLPX_RESOLVE_HOST:
            why = std::format("the proxy could not reach the target ({})", why);
            return Problem::Refused;
        default:
            why = std::format("not a working SOCKS5 proxy ({})", why);
            return Problem::Protocol;
        }
    }
    default: return Problem::Protocol;
    }
}

void reportTransfer(CURL* h, CURLcode code, const Config& c, std::string_view url) {
    if (!c.named() || (c.bypassLocal && c.usable() && isLocalName(hostOf(url)))) return;
    bool worked = false;
    std::string why;
    const Problem p = classify(h, code, c, worked, why);
    if (worked) detail::reportSuccess();
    else if (p != Problem::None)
        detail::reportProblem({p, std::format("{} proxy {}: {}", c.mode == Mode::Http ? "HTTP" : "SOCKS5",
                                              detail::where(c.host, c.port), why)});
}

} // namespace

void reportCurl(void* handle, int code) {
    CURL* h = static_cast<CURL*>(handle);
    const char* url = nullptr;
    curl_easy_getinfo(h, CURLINFO_EFFECTIVE_URL, &url);
    reportTransfer(h, static_cast<CURLcode>(code), current(), url ? url : "");
}

void detail::configured() {}

std::string proxyUrl() {
    const Config c = current();
    switch (c.mode) {
    case Mode::System: return {};
    case Mode::Off: return "direct";
    default: return named(c);
    }
}

bool applyToCurl(void* handle, std::string_view url) {
    CURL* h = static_cast<CURL*>(handle);
    const Config c = current();
    switch (c.mode) {
    case Mode::System:
        if (envProxySet()) return true;
        if (const std::string p = windowsIeProxy(); !p.empty()) {
            curl_easy_setopt(h, CURLOPT_PROXY, p.c_str());
            return true;
        }
        return false;
    case Mode::Off:
        curl_easy_setopt(h, CURLOPT_PROXY, "");
        return false;
    default: break;
    }
    if (c.bypassLocal && c.usable() && isLocalName(hostOf(url))) {
        curl_easy_setopt(h, CURLOPT_PROXY, "");
        return false;
    }
    const std::string proxy = named(c);
    curl_easy_setopt(h, CURLOPT_PROXY, proxy.c_str());
    curl_easy_setopt(h, CURLOPT_NOPROXY, c.bypassLocal ? kLocalNoProxy : "");
    if (c.mode == Mode::Http) curl_easy_setopt(h, CURLOPT_PROXYAUTH, static_cast<long>(CURLAUTH_BASIC));
    return true;
}

uintptr_t openConnection(const std::string& host, uint16_t port, int timeoutMs, const std::atomic<bool>* cancel,
                         std::string& error) {
    CURL* h = curl_easy_init();
    if (!h) {
        error = "libcurl unavailable";
        return static_cast<uintptr_t>(INVALID_SOCKET);
    }
    const std::string url = std::format("http://{}/", authority(Target{host, port}));
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_CONNECT_ONLY, 1L);
    curl_easy_setopt(h, CURLOPT_HTTPPROXYTUNNEL, 1L);
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(timeoutMs));
    curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, static_cast<long>(timeoutMs));
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_XFERINFODATA, const_cast<std::atomic<bool>*>(cancel));
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, +[](void* p, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int {
        const auto* c = static_cast<const std::atomic<bool>*>(p);
        return c && c->load() ? 1 : 0;
    });
    applyToCurl(h, url);
    const Config c = current();
    const CURLcode code = curl_easy_perform(h);
    SOCKET dup = INVALID_SOCKET;
    if (code == CURLE_OK) {
        curl_socket_t s = CURL_SOCKET_BAD;
        if (curl_easy_getinfo(h, CURLINFO_ACTIVESOCKET, &s) == CURLE_OK && s != CURL_SOCKET_BAD) {
            WSAPROTOCOL_INFOW pi{};
            if (WSADuplicateSocketW(static_cast<SOCKET>(s), GetCurrentProcessId(), &pi) == 0) {
                dup = WSASocketW(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, &pi, 0, 0);
                if (dup != INVALID_SOCKET) {
                    u_long nb = 0;
                    ioctlsocket(dup, FIONBIO, &nb);
                }
            }
        }
        if (dup == INVALID_SOCKET) error = "no socket";
    } else if (code == CURLE_ABORTED_BY_CALLBACK) {
        error = "cancelled";
    } else {
        error = curl_easy_strerror(code);
    }
    reportTransfer(h, dup != INVALID_SOCKET ? CURLE_OK : code, c, url);
    curl_easy_cleanup(h);
    return static_cast<uintptr_t>(dup);
}

TestResult test(int timeoutMs) {
    const auto t0 = Clock::now();
    const Config c = current();
    TestResult out;
    auto elapsed = [&] { return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count()); };
    if (c.named()) {
        std::string error;
        const uintptr_t s = openConnection("www.youtube.com", 443, timeoutMs, nullptr, error);
        if (s == static_cast<uintptr_t>(INVALID_SOCKET)) {
            out.report = lastProblem();
            if (out.report.problem == Problem::None) out.report = {Problem::Unreachable, error};
            out.ms = elapsed();
            ST_LOG_INFO(kTag, "test: {}", out.report.detail);
            return out;
        }
        closesocket(static_cast<SOCKET>(s));
    }
    try {
        const auto r = http::get("https://www.youtube.com/generate_204");
        out.status = r.statusCode;
        out.ok = r.statusCode >= 200 && r.statusCode < 300;
        if (!out.ok) out.report = {Problem::Refused, std::format("HTTP {}", r.statusCode)};
    } catch (const std::exception& e) {
        out.report = {Problem::Refused, e.what()};
        if (const Report last = lastProblem(); c.named() && last.problem != Problem::None) out.report = last;
    }
    out.ms = elapsed();
    ST_LOG_INFO(kTag, "test ({}): {} in {} ms{}", modeName(c.mode), out.ok ? "ok" : "failed", out.ms,
                out.ok ? std::string() : ": " + out.report.detail);
    return out;
}

} // namespace st::proxy
