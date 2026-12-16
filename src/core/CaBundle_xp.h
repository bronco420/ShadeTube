#pragma once
// Embedded Mozilla CA bundle helper for Windows XP SP2 (XP's Schannel root store is obsolete).
namespace st::xp {

// Applies the bundled cacert.pem (from resources.rc) to a CURL* easy handle via CURLOPT_CAINFO_BLOB.
void applyCaToCurl(void* curl);

// Loads the bundled cacert.pem into an OpenSSL SSL_CTX* X509_STORE.
void applyCaToSslCtx(void* sslCtx);

// Writes cacert.pem to appData() and sets SSL_CERT_FILE so standalone OpenSSL/curl users find it.
void ensureCaBundleEnv();

} // namespace st::xp
