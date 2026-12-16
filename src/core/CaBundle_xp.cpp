#include "core/CaBundle_xp.h"

#include "core/Paths.h"
#include "core/Resources.h"
#include "core/Utf.h"

#include <curl/curl.h>
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <cstdlib>
#include <fstream>
#include <mutex>
#include <string>

namespace st::xp {

namespace {
std::string& caFilePathStorage() {
    static std::string p;
    return p;
}
} // namespace

void applyCaToCurl(void* handle) {
    CURL* h = static_cast<CURL*>(handle);
    const std::string_view pem = res::load(L"cacert.pem");
    if (!pem.empty()) {
        curl_blob blob{};
        blob.data = const_cast<char*>(pem.data());
        blob.len = pem.size();
        blob.flags = CURL_BLOB_NOCOPY;
        curl_easy_setopt(h, CURLOPT_CAINFO_BLOB, &blob);
    } else if (!caFilePathStorage().empty()) {
        curl_easy_setopt(h, CURLOPT_CAINFO, caFilePathStorage().c_str());
    }
}

void applyCaToSslCtx(void* ctxPtr) {
    SSL_CTX* ctx = static_cast<SSL_CTX*>(ctxPtr);
    const std::string_view pem = res::load(L"cacert.pem");
    if (pem.empty()) {
        if (!caFilePathStorage().empty()) SSL_CTX_load_verify_locations(ctx, caFilePathStorage().c_str(), nullptr);
        else SSL_CTX_set_default_verify_paths(ctx);
        return;
    }
    BIO* bio = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
    if (!bio) return;
    X509_STORE* store = SSL_CTX_get_cert_store(ctx);
    while (X509* cert = PEM_read_bio_X509(bio, nullptr, nullptr, nullptr)) {
        X509_STORE_add_cert(store, cert);
        X509_free(cert);
    }
    ERR_clear_error();
    BIO_free(bio);
}

void ensureCaBundleEnv() {
    static std::once_flag once;
    std::call_once(once, [] {
        const std::string_view pem = res::load(L"cacert.pem");
        if (pem.empty()) return;
        std::error_code ec;
        const auto path = paths::appData() / L"cacert.pem";
        const auto sz = std::filesystem::file_size(path, ec);
        if (ec || sz != pem.size()) {
            std::ofstream f(path, std::ios::binary | std::ios::trunc);
            if (f) f.write(pem.data(), static_cast<std::streamsize>(pem.size()));
        }
        caFilePathStorage() = toUtf8(path.wstring());
        _putenv_s("SSL_CERT_FILE", caFilePathStorage().c_str());
        _putenv_s("CURL_CA_BUNDLE", caFilePathStorage().c_str());
    });
}

} // namespace st::xp
