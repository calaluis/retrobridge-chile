#include "diag_web.hpp"

#include "sdkconfig.h"

#if CONFIG_RB_DIAG_WEB

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "lwip/sockets.h"
#include "rb/diag/diag_api.hpp"
#include "rb/diag/line_capture.hpp"
#include "rb/diag/log_ring.hpp"
#include "rb/diag/redactor.hpp"
#include "wifi_station.hpp"

namespace rb::menusio::diagweb {

namespace {

constexpr const char* kTag = "rb_diag_web";
constexpr const char* kTokenPath = "/sd/retrobridge-diag.txt";
constexpr std::size_t kTokenHeader = rb::diag::DiagApi::kMaxToken + 2;  // one byte over: a longer token fails

// A FreeRTOS critical section: held for one 128-byte slot copy, so a task on the other core spins at most
// that long. Never called from an ISR (esp_log v1 does not log from one through vprintf).
class MuxLock final : public rb::diag::RingLock {
public:
    void lock() noexcept override { portENTER_CRITICAL(&mux_); }
    void unlock() noexcept override { portEXIT_CRITICAL(&mux_); }

private:
    portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
};

uint64_t nowUs() { return static_cast<uint64_t>(esp_timer_get_time()); }

rb::diag::LogEntry g_slots[CONFIG_RB_DIAG_WEB_LINES];
MuxLock g_lock;
rb::diag::LogRing g_ring(g_slots, CONFIG_RB_DIAG_WEB_LINES, g_lock);
rb::diag::Redactor g_redactor;
rb::diag::LineCapture g_capture(g_ring, g_redactor, nowUs);
rb::diag::DiagApi g_api(g_ring);  // the HTTP task only
vprintf_like_t g_console = nullptr;
bool g_started = false;           // the network task only
char g_out[4096];                 // the HTTP task only: one response at a time

// The ring copy, apart from the console call, so its buffers are off the stack before the console runs.
__attribute__((noinline)) void captureLine(const char* format, va_list args) { g_capture.capture(format, args); }

int hook(const char* format, va_list args)
{
    va_list copy;
    va_copy(copy, args);
    captureLine(format, copy);
    va_end(copy);
    return g_console != nullptr ? g_console(format, args) : std::vprintf(format, args);
}

const char* wifiName()
{
    switch (rb::menusio::wifiState()) {
    case WifiState::NoFile: return "no_file";
    case WifiState::BadFile: return "bad_file";
    case WifiState::Failed: return "failed";
    case WifiState::Connecting: return "connecting";
    case WifiState::Connected: return "connected";
    case WifiState::NoNetwork: return "no_network";
    case WifiState::BadKey: return "bad_key";
    }
    return "unknown";
}

// The peer's IPv4 in host order; an IPv6 peer is served only as an IPv4-mapped address.
bool peerIpv4(httpd_req_t* req, uint32_t& address)
{
    struct sockaddr_storage peer {};
    socklen_t length = sizeof peer;
    if (getpeername(httpd_req_to_sockfd(req), reinterpret_cast<struct sockaddr*>(&peer), &length) != 0) {
        return false;
    }
    if (peer.ss_family == AF_INET) {
        address = ntohl(reinterpret_cast<const struct sockaddr_in*>(&peer)->sin_addr.s_addr);
        return true;
    }
#if LWIP_IPV6
    if (peer.ss_family == AF_INET6) {
        const uint8_t* b = reinterpret_cast<const struct sockaddr_in6*>(&peer)->sin6_addr.s6_addr;
        static constexpr uint8_t kMapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
        if (std::memcmp(b, kMapped, sizeof kMapped) == 0) {
            address = (uint32_t{b[12]} << 24) | (uint32_t{b[13]} << 16) | (uint32_t{b[14]} << 8) | b[15];
            return true;
        }
    }
#endif
    return false;
}

const char* statusLine(int code)
{
    switch (code) {
    case 200: return "200 OK";
    case 400: return "400 Bad Request";
    case 401: return "401 Unauthorized";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 429: return "429 Too Many Requests";
    default: return "503 Service Unavailable";
    }
}

esp_err_t serve(httpd_req_t* req)
{
    char path[24] = {};
    std::size_t n = 0;
    while (req->uri[n] != '\0' && req->uri[n] != '?' && n + 1 < sizeof path) {
        path[n] = req->uri[n];
        ++n;
    }
    char query[48] = {};
    const bool hasQuery = httpd_req_get_url_query_str(req, query, sizeof query) == ESP_OK;
    char token[kTokenHeader + 1] = {};
    const bool hasToken = httpd_req_get_hdr_value_str(req, "X-RB-Token", token, sizeof token) != ESP_ERR_NOT_FOUND;
    rb::diag::DiagApi::Request request{};
    request.path = path;
    request.query = hasQuery ? query : nullptr;
    request.token = hasToken ? token : nullptr;
    request.peerKnown = peerIpv4(req, request.peerIpv4);
    request.nowUs = nowUs();
    const rb::diag::StatusInfo status{nowUs(),  static_cast<uint32_t>(esp_get_free_heap_size()),
                                      static_cast<uint32_t>(esp_get_minimum_free_heap_size()), wifiName(),
                                      g_capture.captures(), g_capture.maxCaptureUs()};
    const rb::diag::DiagApi::Response response = g_api.handle(request, status, g_out, sizeof g_out);
    std::memset(token, 0, sizeof token);
    httpd_resp_set_status(req, statusLine(response.status));
    httpd_resp_set_type(req, response.type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
                       "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'");
    return httpd_resp_send(req, response.body, static_cast<ssize_t>(response.length));
}

// The token file: one line. Its text never reaches a log.
bool readToken()
{
    std::FILE* file = std::fopen(kTokenPath, "rb");
    if (file == nullptr) {
        ESP_LOGI(kTag, "diag web off: no %s", kTokenPath);
        return false;
    }
    char text[rb::diag::DiagApi::kMaxToken + 8] = {};
    const std::size_t length = std::fread(text, 1, sizeof text, file);
    std::fclose(file);
    const rb::diag::DiagApi::Config config = g_api.configure(text, length);
    std::memset(text, 0, sizeof text);
    if (config != rb::diag::DiagApi::Config::Enabled) {
        ESP_LOGW(kTag, "diag web off: %s must hold one line of 16..64 bytes (A-Z a-z 0-9 . _ ~ -)", kTokenPath);
        return false;
    }
    return true;
}

}  // namespace

void installCapture() noexcept
{
    if (g_console == nullptr) {
        g_console = esp_log_set_vprintf(hook);
    }
}

void addSecret(const char* secret, std::size_t length) noexcept
{
    if (!g_redactor.addSecret(secret, length)) {
        ESP_LOGW(kTag, "diag web: a secret could not be registered; the panel stays off");
        g_started = true;  // never start: the ring might hold it
    }
}

void startServer() noexcept
{
    if (g_started) {
        return;
    }
    g_started = true;
    if (!readToken()) {
        return;
    }
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.core_id = 0;                            // the SIO task is on core 1
    config.task_priority = tskIDLE_PRIORITY + 1;   // below rb_net, far below rb_sio_menu
    config.stack_size = 6144;
    config.max_open_sockets = 3;
    config.max_uri_handlers = 3;
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 5;
    config.send_wait_timeout = 5;
    httpd_handle_t server = nullptr;
    if (httpd_start(&server, &config) != ESP_OK) {
        ESP_LOGE(kTag, "diag web off: the HTTP server did not start");
        return;
    }
    for (const char* path : {"/logs", "/api/logs", "/api/status"}) {  // GET only: any other method gets 405
        httpd_uri_t uri{};
        uri.uri = path;
        uri.method = HTTP_GET;
        uri.handler = serve;
        if (httpd_register_uri_handler(server, &uri) != ESP_OK) {
            ESP_LOGE(kTag, "diag web: %s not registered", path);
        }
    }
    ESP_LOGI(kTag, "diag web on: /logs on port 80, local network, token required (%u lines in RAM)",
             static_cast<unsigned>(CONFIG_RB_DIAG_WEB_LINES));
}

}  // namespace rb::menusio::diagweb

#else  // !CONFIG_RB_DIAG_WEB

namespace rb::menusio::diagweb {
void installCapture() noexcept {}
void addSecret(const char*, std::size_t) noexcept {}
void startServer() noexcept {}
}  // namespace rb::menusio::diagweb

#endif
