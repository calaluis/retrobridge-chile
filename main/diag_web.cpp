#include "diag_web.hpp"

#include "sdkconfig.h"

#if CONFIG_RB_DIAG_WEB

#include <dirent.h>

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <atomic>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <new>

#include "esp_cpu.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "rb/diag/diag_api.hpp"
#include "rb/diag/dir_listing.hpp"
#include "rb/diag/line_capture.hpp"
#include "rb/diag/lock_stats.hpp"
#include "rb/diag/log_ring.hpp"
#include "rb/diag/op_api.hpp"
#include "rb/diag/op_registry.hpp"
#include "rb/menu/control_ops.hpp"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "rb/diag/panel_slot.hpp"
#include "rb/diag/redactor.hpp"
#include "panel_tnfs.hpp"
#include "rb/net_tnfs/tnfs_client.hpp"
#include "udp_tnfs_port.hpp"
#include "wifi_station.hpp"

namespace rb::menusio::diagweb {

namespace {

constexpr const char* kTag = "rb_diag_web";
constexpr const char* kTokenPath = "/sd/retrobridge-diag.txt";
constexpr const char* kWriteTokenPath = "/sd/retrobridge-diag-escritura.txt";  // E2: the actions' own token
constexpr std::size_t kTokenHeader = rb::diag::DiagApi::kMaxToken + 2;  // one byte over: a longer token fails

constexpr uint32_t kSummaryPeriodMs = 30000;

// A FreeRTOS critical section: held for at most kMaxParts slot copies, so a task on the other core spins at
// most that long. Never called from an ISR (esp_log v1 does not log from one through vprintf). It measures
// itself: the longest hold (CPU cycles, same core inside the section) and the longest wait to enter (the
// global microsecond timer, as a task may change core before it enters). Both maxima are written inside the
// section (one writer at a time) and read by other tasks through LockStats' 32-bit atomics (PR #129, H1).
class MuxLock final : public rb::diag::RingLock {
public:
    void lock() noexcept override
    {
        const int64_t asked = esp_timer_get_time();
        portENTER_CRITICAL(&mux_);
        start_ = esp_cpu_get_cycle_count();
        const int64_t waited = esp_timer_get_time() - asked;
        stats_.recordWait(waited > static_cast<int64_t>(UINT32_MAX) ? UINT32_MAX : static_cast<uint32_t>(waited));
    }
    void unlock() noexcept override
    {
        stats_.recordHold(esp_cpu_get_cycle_count() - start_);
        portEXIT_CRITICAL(&mux_);
    }
    uint32_t holdMaxUs() const noexcept { return stats_.holdMaxCycles() / esp_rom_get_cpu_ticks_per_us(); }
    uint32_t waitMaxUs() const noexcept { return stats_.waitMaxUs(); }

private:
    portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
    uint32_t start_ = 0;  // only touched inside the section
    rb::diag::LockStats stats_;
};

uint64_t nowUs() { return static_cast<uint64_t>(esp_timer_get_time()); }

rb::diag::LogEntry g_slots[CONFIG_RB_DIAG_WEB_LINES];
MuxLock g_lock;
rb::diag::LogRing g_ring(g_slots, CONFIG_RB_DIAG_WEB_LINES, g_lock);
rb::diag::Redactor g_redactor;
rb::diag::LineCapture g_capture(g_ring, g_redactor, nowUs);
rb::diag::DiagApi g_api(g_ring);  // the HTTP task only
vprintf_like_t g_console = nullptr;
std::atomic<TaskHandle_t> g_sioTask{nullptr};  // set once by the SIO task itself
bool g_started = false;           // the network task only
char g_out[4096];                 // the HTTP task only: one response at a time
rb::diag::PanelSlot g_panel;      // panel-control-web E1: written by the SIO task only, read by the HTTP task
rb::diag::PanelState g_panelRead; // the HTTP task only: the last copy read from g_panel
std::atomic<uint32_t> g_httpStackFreeMin{0};  // plan E1 section 3: written by the HTTP task, read by the summary
std::atomic<bool> g_serving{false};  // set once the server listens; read by the SIO task

void yieldToOthers() { taskYIELD(); }

// panel-control-web E2 T4: /api/op. The codes of OpApi are those of ControlOps.
using rb::host::ControlOp;
using rb::host::ControlResult;
static_assert(static_cast<int>(ControlOp::ReturnToMenu) == static_cast<int>(rb::diag::OpCode::Menu) &&
                  static_cast<int>(ControlOp::RewindTape) == static_cast<int>(rb::diag::OpCode::Rewind) &&
                  static_cast<int>(ControlOp::MountDrive) == static_cast<int>(rb::diag::OpCode::Mount) &&
                  static_cast<int>(ControlOp::UnmountDrive) == static_cast<int>(rb::diag::OpCode::Unmount) &&
                  static_cast<int>(ControlOp::MountTape) == static_cast<int>(rb::diag::OpCode::Tape) &&
                  static_cast<int>(ControlOp::EjectTape) == static_cast<int>(rb::diag::OpCode::Eject),
              "OpCode follows ControlOp");
static_assert(static_cast<int>(ControlResult::Done) == 2 && static_cast<int>(ControlResult::Failed) == 7 &&
                  static_cast<int>(ControlResult::AtariUnknown) + 1 == static_cast<int>(rb::diag::kOpResults),
              "OpApi's result names follow ControlResult");
static_assert(rb::diag::OpOrder::kMaxPath == rb::host::ControlRequest::kMaxPath, "one path limit");

std::atomic<rb::host::ControlMailbox*> g_box{nullptr};  // set once by the SIO side before the first IP

// One order's memory, PSRAM, taken per POST and freed after the answer (plan 3: heap per order <= 2 KB).
struct OpWork {
    rb::diag::OpApi::Work api;
    rb::host::ControlRequest request;
};

class MailboxSink final : public rb::diag::OpSink {
public:
    bool available(uint8_t op) const noexcept override
    {
        if (g_box.load(std::memory_order_acquire) == nullptr) {
            return false;
        }
        const auto code = static_cast<ControlOp>(op);
        if (code == ControlOp::RewindTape || code == ControlOp::MountTape || code == ControlOp::EjectTape) {
            return g_panel.read(g_panelRead, yieldToOthers) && g_panelRead.hasTape;  // the package has C:
        }
        return true;
    }
    bool post(const rb::diag::OpOrder& order, uint32_t& boxTicket) noexcept override
    {
        rb::host::ControlMailbox* box = g_box.load(std::memory_order_acquire);
        if (box == nullptr || scratch == nullptr) {
            return false;
        }
        rb::host::ControlRequest& request = *scratch;
        request.op = static_cast<ControlOp>(order.op);
        request.drive = order.drive;
        request.source = order.source;
        request.pathLength = order.pathLength;
        std::memcpy(request.path, order.path, sizeof request.path);
        return box->post(request, boxTicket);
    }
    bool result(uint32_t boxTicket, uint8_t& out) noexcept override
    {
        rb::host::ControlMailbox* box = g_box.load(std::memory_order_acquire);
        ControlResult result = ControlResult::Idle;
        if (box == nullptr || !box->result(boxTicket, result)) {
            return false;
        }
        out = static_cast<uint8_t>(result);
        return true;
    }
    rb::host::ControlRequest* scratch = nullptr;  // the POST's OpWork, while it runs
};

MailboxSink g_sink;
rb::diag::OpRegistry* g_registry = nullptr;  // PSRAM; the HTTP task only, once started
rb::diag::OpApi* g_ops = nullptr;

template <typename T, typename... Args>
T* inPsram(Args&&... args)
{
    void* memory = heap_caps_malloc(sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (memory == nullptr) {
        memory = heap_caps_malloc(sizeof(T), MALLOC_CAP_8BIT);
    }
    return memory != nullptr ? new (memory) T(static_cast<Args&&>(args)...) : nullptr;
}

void logFinished(uint32_t boot, uint32_t ticket, uint8_t op, uint8_t drive, uint8_t result)
{
    // CA3: ticket, operation, drive and result; never the path nor a token.
    ESP_LOGI(kTag, "web_op ticket=%lu.%lu op=%s drive=%u result=%s", static_cast<unsigned long>(boot),
             static_cast<unsigned long>(ticket), rb::diag::OpApi::opName(op), static_cast<unsigned>(drive),
             rb::diag::OpApi::resultName(result));
}

// The TNFS client's clock on the HTTP task.
class EspTnfsClock final : public rb::net_tnfs::TnfsClock {
public:
    uint64_t nowMicros() const override { return static_cast<uint64_t>(esp_timer_get_time()); }
    void sleepUntil(uint64_t micros) override
    {
        const uint64_t now = nowMicros();
        if (micros > now) {
            const TickType_t ticks = pdMS_TO_TICKS((micros - now + 999) / 1000);
            vTaskDelay(ticks > 0 ? ticks : 1);
        }
    }
};

// One TNFS listing (T3d), on the heap only while it runs (plan 3): the explorer's own name lookup, socket and
// client, never the menu's. Every wait of the client ends at `deadlineUs` (DeadlinePort).
// The name lookup (lwIP getaddrinfo) is not bounded by the 3 s budget: with a DNS that does not answer it can
// take tens of seconds. The explorer remembers the last answer (one source, ~60 B): an address for 60 s, a
// failure for 30 s, so only the first page of a source may wait for DNS and a dead name does not hold the HTTP
// task on every click. The HTTP task only.
class CachedResolver final : public rb::host::NameResolver {
public:
    rb::core::Result<uint32_t> resolveIpv4(const char* name) override
    {
        const uint64_t now = nowUs();
        if (used_ && std::strcmp(name_, name) == 0 && now - atUs_ < (ok_ ? 60000000u : 30000000u)) {
            if (ok_) {
                return ip_;
            }
            return rb::core::Failure{rb::core::ErrorCode::NotFound};
        }
        const rb::core::Result<uint32_t> got = system_.resolveIpv4(name);
        if (std::strlen(name) < sizeof name_) {  // always so: the panel state holds the names
            std::snprintf(name_, sizeof name_, "%s", name);
            used_ = true;
            ok_ = got.ok();
            ip_ = ok_ ? got.value() : 0;
            atUs_ = nowUs();
        }
        return got;
    }

private:
    rb::host::SystemNameResolver system_;
    char name_[rb::diag::PanelState::kSourceName] = {};
    uint32_t ip_ = 0;
    uint64_t atUs_ = 0;
    bool used_ = false;
    bool ok_ = false;
};
CachedResolver g_resolver;

struct TnfsRequest {
    explicit TnfsRequest(uint64_t deadlineUs) noexcept : deadline(udp, clock, deadlineUs), client(deadline, clock) {}
    rb::host::UdpTnfsPort udp{g_resolver};
    EspTnfsClock clock;
    rb::menusio::DeadlinePort deadline;
    rb::net_tnfs::TnfsClient client;
    rb::menusio::TnfsPageLister lister;
};

// The explorer (E1 revision 4, plan 2.3), from the HTTP task, only after the token check (DiagApi calls it).
// Source 1, the microSD: FATFS serializes with its own lock; a folder is read once per page, in one pass, and
// closed. Sources 2.., the TNFS servers of the menu, by the name the panel state holds (never one from the
// request): READDIR and STAT within TnfsPageLister::kBudgetUs, then UMOUNT without waiting. Names only: no file
// is opened anywhere.
class PanelDirs final : public rb::diag::DirSource {
public:
    rb::diag::DirResult list(unsigned src, const char* path, rb::diag::DirPage& page) noexcept override
    {
        if (!known) {
            return rb::diag::DirResult::Unavailable;  // no panel state yet: try again
        }
        if (src >= 2) {
            return listTnfs(src, path, page);
        }
        if (src != 1 || !sdPresent) {
            return rb::diag::DirResult::NoSource;
        }
        char full[sizeof "/sd" + rb::diag::DirQuery::kMaxPath];
        std::snprintf(full, sizeof full, "/sd%s", std::strcmp(path, "/") == 0 ? "" : path);
        DIR* dir = opendir(full);
        if (dir == nullptr) {
            return rb::diag::DirResult::NotFound;
        }
        errno = 0;
        while (const dirent* entry = readdir(dir)) {
            page.offer(entry->d_name, std::strlen(entry->d_name), entry->d_type == DT_DIR);
        }
        const bool failed = errno != 0;  // readdir gives null at the end and on an error; only the error sets errno
        closedir(dir);
        return failed ? rb::diag::DirResult::Unavailable : rb::diag::DirResult::Ok;
    }
    bool known = false;      // the panel state of this request was read (g_panelRead)
    bool sdPresent = false;  // from it

private:
    static rb::diag::DirResult listTnfs(unsigned src, const char* path, rb::diag::DirPage& page) noexcept
    {
        const unsigned count = g_panelRead.sourceCount < rb::diag::PanelState::kSources
                                   ? g_panelRead.sourceCount
                                   : static_cast<unsigned>(rb::diag::PanelState::kSources);
        if (src > count) {
            return rb::diag::DirResult::NoSource;
        }
        const char* server = g_panelRead.sources[src - 1];
        if (server[0] == '\0') {
            return rb::diag::DirResult::NoSource;
        }
        const uint64_t deadline = nowUs() + rb::menusio::TnfsPageLister::kBudgetUs;
        std::unique_ptr<TnfsRequest> tnfs(new (std::nothrow) TnfsRequest(deadline));
        if (tnfs == nullptr) {
            return rb::diag::DirResult::Unavailable;
        }
        if (!tnfs->udp.open(server).ok()) {  // the name does not resolve, or no socket
            return rb::diag::DirResult::NoResponse;
        }
        const rb::diag::DirResult result = tnfs->lister.list(tnfs->client, tnfs->clock, deadline, path, page);
        if (tnfs->client.mounted()) {
            tnfs->deadline.lift();                // past the budget too: the session must not stay open
            tnfs->client.umountWithoutWaiting();  // one datagram: the server's session ends
        }
        tnfs->udp.close();
        return result;
    }
};
PanelDirs g_dirs;  // the HTTP task only

// One /api/dir request, on the heap (~5 KB, plan 3): the query as the client sent it and the page.
struct DirRequest {
    char query[512];  // CONFIG_HTTPD_MAX_URI_LEN: a longer URI never reaches the handler
    rb::diag::DirWork work;
};
// Plan 3: at most 6 KB of heap per /api/dir request, both blocks together (a TNFS page holds both).
static_assert(sizeof(DirRequest) + sizeof(TnfsRequest) <= 6144, "the explorer's heap budget (plan 3)");

// The signal of the access point, for /api/state. Only the RSSI leaves this function: the record (SSID, BSSID)
// is wiped before it returns.
void addSignal(rb::diag::PanelState& state)
{
    wifi_ap_record_t ap{};
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        state.hasRssi = true;
        state.rssi = ap.rssi;
    }
    std::memset(&ap, 0, sizeof ap);
}

// The ring copy, apart from the console call, so its buffers are off the stack before the console runs.
__attribute__((noinline)) void captureLine(const char* format, va_list args)
{
    const bool sio = xTaskGetCurrentTaskHandle() == g_sioTask.load(std::memory_order_relaxed);
    g_capture.capture(format, args, sio);
}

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

rb::diag::StatusInfo currentStatus()
{
    return rb::diag::StatusInfo{nowUs(),
                                static_cast<uint32_t>(esp_get_free_heap_size()),
                                static_cast<uint32_t>(esp_get_minimum_free_heap_size()),
                                wifiName(),
                                g_capture.captures(),
                                g_capture.maxCaptureUs(),
                                g_capture.sioCaptures(),
                                g_capture.sioMaxCaptureUs(),
                                g_lock.holdMaxUs(),
                                g_lock.waitMaxUs(),
                                g_httpStackFreeMin.load(std::memory_order_relaxed)};
}

// Every 30 s, one line with every measure when one of the maxima, the drops or the cuts changed: the log (and
// the exported text) carries the evidence. Core 0, the lowest priority above idle.
void summaryTask(void*)
{
    uint32_t last[6] = {};
    bool first = true;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(kSummaryPeriodMs));
        const rb::diag::StatusInfo status = currentStatus();
        const rb::diag::RingStats ring = g_ring.stats();
        uint32_t now[6] = {status.maxCaptureUs, status.sioMaxCaptureUs, status.lockHoldMaxUs,
                                 status.lockWaitMaxUs, ring.dropped,        ring.truncated};
        if (first || std::memcmp(now, last, sizeof now) != 0) {
            char line[240];
            rb::diag::formatSummary(ring, status, line, sizeof line);
            ESP_LOGI(kTag, "%s", line);
            if (first || now[1] != last[1]) {  // N2: which SIO line set the maximum (redacted, 40 bytes)
                ESP_LOGI(kTag, "SIO lenta: %s", g_capture.sioSlowestText());
            }
            if (first) {  // N2 diagnostic: from now on the SIO maximum excludes the boot
                g_capture.resetSioMax();
                now[1] = 0;
            }
            std::memcpy(last, now, sizeof now);
            first = false;
        }
    }
}

const char* statusLine(int code)
{
    switch (code) {
    case 200: return "200 OK";
    case 202: return "202 Accepted";
    case 409: return "409 Conflict";
    case 413: return "413 Payload Too Large";
    case 422: return "422 Unprocessable Entity";
    case 400: return "400 Bad Request";
    case 401: return "401 Unauthorized";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 414: return "414 URI Too Long";
    case 429: return "429 Too Many Requests";
    case 507: return "507 Insufficient Storage";
    case 504: return "504 Gateway Timeout";
    default: return "503 Service Unavailable";
    }
}

esp_err_t sendResponse(httpd_req_t* req, const rb::diag::DiagApi::Response& response);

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
    if (std::strcmp(path, "/api/state") == 0) {  // read only when asked: at most kReadAttempts tries
        request.panel = g_panel.read(g_panelRead, yieldToOthers) ? &g_panelRead : nullptr;
        request.redactor = &g_redactor;
        if (request.panel != nullptr) {
            addSignal(g_panelRead);
        }
    }
    std::unique_ptr<DirRequest> dir;
    if (std::strcmp(path, "/api/dir") == 0) {  // the folder is read inside handle(), after the token check
        dir.reset(new (std::nothrow) DirRequest);
        if (dir != nullptr) {
            const bool known = g_panel.read(g_panelRead, yieldToOthers);
            g_dirs.known = known;
            g_dirs.sdPresent = known && g_panelRead.sdPresent;
            request.tapes = known && g_panelRead.hasTape;
            const esp_err_t got = httpd_req_get_url_query_str(req, dir->query, sizeof dir->query);
            request.query = got == ESP_OK ? dir->query : nullptr;
            request.queryTooLong = got == ESP_ERR_HTTPD_RESULT_TRUNC;
            request.dirWork = &dir->work;
            request.dirSource = &g_dirs;
            request.redactor = &g_redactor;
        }
    }
    // On the HTTP task: its stack's high-water mark so far (bytes in ESP-IDF), /api/dir with TNFS included.
    g_httpStackFreeMin.store(static_cast<uint32_t>(uxTaskGetStackHighWaterMark(nullptr)), std::memory_order_relaxed);
    const rb::diag::StatusInfo status = currentStatus();
    const rb::diag::DiagApi::Response response = g_api.handle(request, status, g_out, sizeof g_out);
    std::memset(token, 0, sizeof token);
    return sendResponse(req, response);
}

// A header into `out`. False and `tooLong` set when it does not fit; absent: out = "".
bool header(httpd_req_t* req, const char* name, char* out, std::size_t cap, bool& tooLong)
{
    out[0] = '\0';
    const esp_err_t got = httpd_req_get_hdr_value_str(req, name, out, cap);
    if (got == ESP_ERR_HTTPD_RESULT_TRUNC) {
        tooLong = true;
        out[0] = '\0';
    }
    return got == ESP_OK;
}

// E2 T4: POST /api/op. Head checked first; the body is read only then, into PSRAM.
esp_err_t servePost(httpd_req_t* req)
{
    if (g_ops == nullptr) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_send(req, nullptr, 0);
    }
    char token[kTokenHeader + 1] = {};
    char write[kTokenHeader + 1] = {};
    char origin[80] = {};
    char host[64] = {};
    bool tooLong = false;
    rb::diag::OpApi::Head head;
    head.readToken = header(req, "X-RB-Token", token, sizeof token, tooLong) ? token : nullptr;
    head.writeToken = header(req, "X-RB-Write", write, sizeof write, tooLong) ? write : nullptr;
    head.origin = header(req, "Origin", origin, sizeof origin, tooLong) ? origin : nullptr;
    head.host = header(req, "Host", host, sizeof host, tooLong) ? host : nullptr;
    head.headerTooLong = tooLong;
    head.peerKnown = peerIpv4(req, head.peerIpv4);
    head.nowUs = nowUs();
    head.contentLength = req->content_len;
    rb::diag::DiagApi::Response response = g_ops->precheck(head, g_out, sizeof g_out);
    bool bodyRead = false;
    if (response.status == 0) {
        OpWork* work = inPsram<OpWork>();
        if (work == nullptr) {
            response = {503, "text/plain; charset=utf-8", g_out, 0};
        } else {
            std::size_t got = 0;
            bool readOk = true;
            int timeouts = 0;
            while (got < head.contentLength) {
                const int n = httpd_req_recv(req, work->api.body + got, head.contentLength - got);
                if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 2) {
                    continue;  // one more wait (recv_wait_timeout), then the order is dropped
                }
                if (n <= 0) {
                    readOk = false;
                    break;
                }
                got += static_cast<std::size_t>(n);
            }
            if (readOk) {
                bodyRead = true;
                g_sink.scratch = &work->request;
                response = g_ops->post(head, work->api, got, g_out, sizeof g_out);
                g_sink.scratch = nullptr;
            } else {
                response = {400, "text/plain; charset=utf-8", g_out, 0};
            }
            work->~OpWork();
            heap_caps_free(work);
        }
    }
    std::memset(token, 0, sizeof token);
    std::memset(write, 0, sizeof write);
    g_httpStackFreeMin.store(static_cast<uint32_t>(uxTaskGetStackHighWaterMark(nullptr)), std::memory_order_relaxed);
    if (!bodyRead) {
        // Review T4: a body not read (refused head, or cut) is never drained: the socket closes after the answer.
        httpd_resp_set_hdr(req, "Connection", "close");
        sendResponse(req, response);
        return ESP_FAIL;
    }
    return sendResponse(req, response);
}

// E2 T4: GET /api/op (actions on?), ?ticket=<boot>.<n> or ?rid=<32 hex>. The read token only.
esp_err_t serveOpGet(httpd_req_t* req)
{
    if (g_ops == nullptr) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_send(req, nullptr, 0);
    }
    char query[64] = {};
    const esp_err_t got = httpd_req_get_url_query_str(req, query, sizeof query);
    char token[kTokenHeader + 1] = {};
    const bool hasToken = httpd_req_get_hdr_value_str(req, "X-RB-Token", token, sizeof token) != ESP_ERR_NOT_FOUND;
    uint32_t peer = 0;
    const bool peerKnown = peerIpv4(req, peer);
    const char* q = got == ESP_OK ? query : got == ESP_ERR_HTTPD_RESULT_TRUNC ? "?" : nullptr;  // too long: 400
    const rb::diag::DiagApi::Response response =
        g_ops->get(q, hasToken ? token : nullptr, peerKnown, peer, nowUs(), g_out, sizeof g_out);
    std::memset(token, 0, sizeof token);
    return sendResponse(req, response);
}

esp_err_t sendResponse(httpd_req_t* req, const rb::diag::DiagApi::Response& response)
{
    httpd_resp_set_status(req, statusLine(response.status));
    httpd_resp_set_type(req, response.type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
                       "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'");
    return httpd_resp_send(req, response.body, static_cast<ssize_t>(response.length));
}

// E2 T4: the write token file, one line of 16..64 bytes. Its text never reaches a log.
void readWriteToken()
{
    g_registry = inPsram<rb::diag::OpRegistry>(esp_random() | 1u);  // the boot number: a ticket names its boot
    g_ops = g_registry != nullptr ? inPsram<rb::diag::OpApi>(g_api, *g_registry, g_sink) : nullptr;
    if (g_ops == nullptr) {
        ESP_LOGW(kTag, "diag web: no memory for the actions; they stay off");
        return;
    }
    g_ops->setRedactor(&g_redactor);
    g_ops->setLog(logFinished);
    std::FILE* file = std::fopen(kWriteTokenPath, "rb");
    if (file == nullptr) {
        ESP_LOGI(kTag, "diag web: actions off (no %s)", kWriteTokenPath);
        return;
    }
    char text[rb::diag::DiagApi::kMaxToken + 8] = {};
    const std::size_t length = std::fread(text, 1, sizeof text, file);
    std::fclose(file);
    const rb::diag::OpApi::Config config = g_ops->configure(text, length);
    std::memset(text, 0, sizeof text);
    switch (config) {
    case rb::diag::OpApi::Config::Enabled:
        ESP_LOGI(kTag, "diag web: actions on (write token required)");
        break;
    case rb::diag::OpApi::Config::SameAsRead:
        ESP_LOGW(kTag, "diag web: actions off: the write token must differ from the read token");
        break;
    default:
        ESP_LOGW(kTag, "diag web: actions off: %s must hold one line of 16..64 bytes (A-Z a-z 0-9 . _ ~ -)",
                 kWriteTokenPath);
        break;
    }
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
    if (g_console != nullptr) {
        return;
    }
    g_console = esp_log_set_vprintf(hook);
    if (xTaskCreatePinnedToCore(summaryTask, "rb_diag_sum", 4096, nullptr, tskIDLE_PRIORITY + 1, nullptr, 0) !=
        pdPASS) {
        ESP_LOGW(kTag, "diag web: summary task not created (measures only in /api/status)");
    }
}

void watchSioTask(void* task) noexcept { g_sioTask.store(static_cast<TaskHandle_t>(task), std::memory_order_relaxed); }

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
    readWriteToken();
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.core_id = 0;                            // the SIO task is on core 1
    config.task_priority = tskIDLE_PRIORITY + 1;   // below rb_net, far below rb_sio_menu
    config.stack_size = 6144;
    config.max_open_sockets = 3;
    config.max_uri_handlers = 8;  // E2: GET and POST /api/op
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 5;
    config.send_wait_timeout = 5;
    httpd_handle_t server = nullptr;
    if (httpd_start(&server, &config) != ESP_OK) {
        ESP_LOGE(kTag, "diag web off: the HTTP server did not start");
        return;
    }
    for (const char* path : {"/", "/logs", "/api/logs", "/api/status", "/api/state", "/api/dir"}) {  // GET only: any other method gets 405
        httpd_uri_t uri{};
        uri.uri = path;
        uri.method = HTTP_GET;
        uri.handler = serve;
        if (httpd_register_uri_handler(server, &uri) != ESP_OK) {
            ESP_LOGE(kTag, "diag web: %s not registered", path);
        }
    }
    for (const httpd_method_t method : {HTTP_GET, HTTP_POST}) {
        httpd_uri_t uri{};
        uri.uri = "/api/op";
        uri.method = method;
        uri.handler = method == HTTP_POST ? servePost : serveOpGet;
        if (httpd_register_uri_handler(server, &uri) != ESP_OK) {
            ESP_LOGE(kTag, "diag web: /api/op not registered");
        }
    }
    g_serving.store(true, std::memory_order_release);
    ESP_LOGI(kTag, "diag web on: panel / and /logs on port 80, local network, token required (%u lines in RAM)",
             static_cast<unsigned>(CONFIG_RB_DIAG_WEB_LINES));
}

bool panelWanted() noexcept { return g_serving.load(std::memory_order_acquire); }

void setControlMailbox(rb::host::ControlMailbox* box) noexcept { g_box.store(box, std::memory_order_release); }

void publishPanel(rb::diag::PanelState& state) noexcept
{
    const char* wifi = wifiName();
    std::size_t i = 0;
    for (; wifi[i] != '\0' && i + 1 < sizeof state.wifi; ++i) {
        state.wifi[i] = wifi[i];
    }
    state.wifi[i] = '\0';
    if (!g_panel.holds(state)) {
        g_panel.publish(state);
    }
}

}  // namespace rb::menusio::diagweb

#else  // !CONFIG_RB_DIAG_WEB

namespace rb::menusio::diagweb {
void installCapture() noexcept {}
void watchSioTask(void*) noexcept {}
void addSecret(const char*, std::size_t) noexcept {}
void startServer() noexcept {}
void setControlMailbox(rb::host::ControlMailbox*) noexcept {}
bool panelWanted() noexcept { return false; }
void publishPanel(rb::diag::PanelState&) noexcept {}
}  // namespace rb::menusio::diagweb

#endif
