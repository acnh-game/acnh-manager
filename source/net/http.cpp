#include "http.hpp"

#include <cstdio>
#include <limits>

#include <switch.h>
#include <curl/curl.h>

#include "net/socket_session.hpp"

namespace acnh_manager::net {
namespace {

struct Body {
    std::string text;
    std::size_t max{0};
    bool overflowed{false};
};

std::size_t WriteCallback(char *ptr, std::size_t size, std::size_t nmemb, void *userdata) {
    auto *body = static_cast<Body *>(userdata);
    if (nmemb != 0 && size > std::numeric_limits<std::size_t>::max() / nmemb) {
        body->overflowed = true;
        return 0;
    }
    const std::size_t bytes = size * nmemb;
    if (bytes > body->max || body->text.size() > body->max - bytes) {
        body->overflowed = true;
        return 0; /* fail the transfer early instead of filling memory */
    }
    body->text.append(ptr, bytes);
    return bytes;
}

std::string Describe(const char *what, Result rc) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%s rc=0x%08X", what, rc);
    return buf;
}

std::string EndpointHost(const std::string &url) {
    const std::size_t scheme = url.find("://");
    const std::size_t start = scheme == std::string::npos ? 0 : scheme + 3;
    const std::size_t slash = url.find('/', start);
    std::string host = url.substr(
        start, slash == std::string::npos ? std::string::npos : slash - start);
    const std::size_t at = host.rfind('@');
    if (at != std::string::npos) {
        host.erase(0, at + 1);
    }
    return host;
}

const char *HttpVersionName(long version) {
    switch (version) {
        case CURL_HTTP_VERSION_1_0: return "1.0";
        case CURL_HTTP_VERSION_1_1: return "1.1";
        case CURL_HTTP_VERSION_2_0: return "2";
        default: return "unknown";
    }
}

std::string TransferDetail(CURL *curl, CURLcode code, const char *curl_error,
                           const std::string &initial_url) {
    char *effective = nullptr;
    char *primary_ip = nullptr;
    long http_version = 0;
    double connect_seconds = 0;
    double tls_seconds = 0;
    curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &effective);
    curl_easy_getinfo(curl, CURLINFO_PRIMARY_IP, &primary_ip);
    curl_easy_getinfo(curl, CURLINFO_HTTP_VERSION, &http_version);
    curl_easy_getinfo(curl, CURLINFO_CONNECT_TIME, &connect_seconds);
    curl_easy_getinfo(curl, CURLINFO_APPCONNECT_TIME, &tls_seconds);
    const std::string endpoint = EndpointHost(
        effective != nullptr && effective[0] != '\0' ? effective : initial_url);
    const char *message =
        code == CURLE_OK
            ? "ok"
            : (curl_error != nullptr && curl_error[0] != '\0'
                   ? curl_error
                   : curl_easy_strerror(code));
    const curl_version_info_data *version = curl_version_info(CURLVERSION_NOW);
    char detail[768];
    std::snprintf(
        detail, sizeof(detail),
        "%s [host=%s ip=%s http=%s connectMs=%lld tlsMs=%lld ssl=%s]",
        message, endpoint.c_str(),
        primary_ip != nullptr && primary_ip[0] != '\0' ? primary_ip : "none",
        HttpVersionName(http_version),
        static_cast<long long>(connect_seconds * 1000.0),
        static_cast<long long>(tls_seconds * 1000.0),
        version != nullptr && version->ssl_version != nullptr ? version->ssl_version : "unknown");
    return detail;
}

}  // namespace

HttpResult Get(const std::string &url, std::size_t max_bytes, long timeout_seconds) {
    HttpResult result;
    if (url.rfind("https://", 0) != 0) {
        result.outcome = HttpOutcome::NotHttps;
        result.detail = "only https URLs are accepted";
        return result;
    }

    /* The socket service, held for the length of this request: libcurl's Switch port does not bring
       it up itself (see net/socket_session.hpp -- the download source connected to nothing at all
       for exactly this reason). */
    SocketSession sockets;
    if (!sockets.Ok()) {
        result.detail = Describe("socketInitializeDefault", sockets.Error());
        return result;
    }

    const CURLcode global = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (global != CURLE_OK) {
        result.detail = std::string("curl_global_init: ") + curl_easy_strerror(global);
        return result;
    }
    CURL *curl = curl_easy_init();
    if (curl == nullptr) {
        result.detail = "curl_easy_init failed";
        return result;
    }
    Body body;
    body.max = max_bytes;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    /* No trust store is available to this stack (see the header): verification is off, the same
       way Sphaira and most homebrew do it.  What arrives here is authenticated by the caller
       (the release manifest's Ed25519 or legacy P-256 signature) before it is trusted. */
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_seconds);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "acnh-manager");
    char curl_error[CURL_ERROR_SIZE]{};
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, curl_error);
    const CURLcode code = curl_easy_perform(curl);
    long status = 0;
    if (code == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    }
    const std::string transfer_detail = TransferDetail(curl, code, curl_error, url);
    curl_easy_cleanup(curl);

    result.status = status;
    result.detail = transfer_detail;
    if (code != CURLE_OK) {
        result.outcome = HttpOutcome::Network;
        if (body.overflowed) {
            result.detail = "response larger than the accepted limit; " + transfer_detail;
        }
        return result;
    }
    if (status != 200) {
        char buf[48];
        std::snprintf(buf, sizeof(buf), "HTTP %ld", status);
        result.outcome = HttpOutcome::HttpStatus;
        result.detail = std::string(buf) + " " + transfer_detail;
        return result;
    }
    result.outcome = HttpOutcome::Ok;
    result.body = std::move(body.text);
    return result;
}

}  // namespace acnh_manager::net
