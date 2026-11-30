#include "rb/esp/cassette_service.hpp"

#include <cstdio>
#include <new>

#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

namespace rb::esp {

namespace {

constexpr const char* kTag = "cassette";
constexpr TickType_t kLoopPeriod = pdMS_TO_TICKS(2);
constexpr TickType_t kIdlePeriod = pdMS_TO_TICKS(10);
constexpr TickType_t kReplyTimeout = pdMS_TO_TICKS(2000);
constexpr uint32_t kLoopStackBytes = 8192;      // mount: paths, stdio, VFS and FATFS
constexpr uint32_t kProducerStackBytes = 6144;  // stdio, VFS and FATFS
constexpr uint32_t kCutLogStackBytes = 3072;    // ESP_LOGW only
constexpr UBaseType_t kCutLogPriority = 1;      // below the loop (5), the producer (4) and the commands
constexpr TickType_t kCutLogPeriod = pdMS_TO_TICKS(100);
#if CONFIG_RB_CAS_ENGINE_FUJINET
EspDataIn* g_fujiFlush = nullptr;  // the UART the owner's engine waits for before it takes DATA IN
// Bounded (review of PR #122, H3): FujiTapeLoop already flushed every record before a run, so this
// returns at once as a rule; a line that never drains is given up after the runner's stall time.
void fujiFlushOutput()
{
    for (uint32_t ms = 0; g_fujiFlush != nullptr && !g_fujiFlush->drained(); ++ms) {
        if (ms >= rb::fujinet::FujiTapeRunner::kStallMs) {
            ESP_LOGE(kTag, "FujiNet engine: DATA IN did not drain before the run");
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}
#endif

}  // namespace

bool EspMotorIn::configure(const rb::board::BoardProfile& profile) noexcept
{
    const auto granted = rb::board::validate_for_motor(profile);
    if (!granted.ok()) {
        return false;  // M3a not signed: GPIO36 is not touched
    }
    const int8_t pin = granted.value().pin();
    gpio_config_t config{};
    config.pin_bit_mask = 1ULL << pin;
    config.mode = GPIO_MODE_INPUT;  // input only: MOTOR is never driven
    config.pull_up_en = GPIO_PULLUP_DISABLE;
    config.pull_down_en = GPIO_PULLDOWN_DISABLE;
    config.intr_type = GPIO_INTR_DISABLE;
    if (gpio_config(&config) != ESP_OK) {
        return false;
    }
    pin_ = pin;
    return true;
}

bool EspMotorIn::on() const
{
    return pin_ >= 0 && gpio_get_level(static_cast<gpio_num_t>(pin_)) == 1;
}

CassetteService::CassetteService(const char* root, EspMotorIn& motor, EspDataIn& dataIn) noexcept
    : motor_(motor), dataIn_(dataIn), files_(root)
{
}

void CassetteService::release() noexcept
{
    if (producer_ != nullptr) {
        vTaskDelete(producer_);
        producer_ = nullptr;
    }
    if (requests_ != nullptr) {
        vQueueDelete(requests_);
        requests_ = nullptr;
    }
    if (replies_ != nullptr) {
        vQueueDelete(replies_);
        replies_ = nullptr;
    }
    if (callers_ != nullptr) {
        vSemaphoreDelete(callers_);
        callers_ = nullptr;
    }
    heap_caps_free(bank_);
    heap_caps_free(tableA_);
    heap_caps_free(tableB_);
    bank_ = nullptr;
    tableA_ = nullptr;
    tableB_ = nullptr;
}

uint32_t CassetteService::lastTickUs() const noexcept { return lastTickUs_.load(std::memory_order_acquire); }

bool CassetteService::start() noexcept
{
    if (started() || attempted_) {
        return started();  // once: a failed start is not retried
    }
    attempted_ = true;
    const uint32_t caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    const std::size_t tableBytes = kSegments * sizeof(rb::cassette::CasSegment);
    bank_ = static_cast<uint8_t*>(heap_caps_malloc(kBankBytes, caps));
    tableA_ = static_cast<rb::cassette::CasSegment*>(heap_caps_malloc(tableBytes, caps));
    tableB_ = static_cast<rb::cassette::CasSegment*>(heap_caps_malloc(tableBytes, caps));
    callers_ = xSemaphoreCreateMutex();
    requests_ = xQueueCreate(1, sizeof(Request));
    replies_ = xQueueCreate(1, sizeof(Reply));
    if (bank_ == nullptr || tableA_ == nullptr || tableB_ == nullptr || callers_ == nullptr || requests_ == nullptr ||
        replies_ == nullptr) {
        ESP_LOGE(kTag, "no PSRAM for the cassette (bank %u bytes): cassette disabled",
                 static_cast<unsigned>(kBankBytes));
        release();
        return false;
    }
    for (std::size_t i = 0; i < kSegments; ++i) {
        new (&tableA_[i]) rb::cassette::CasSegment{};
        new (&tableB_[i]) rb::cassette::CasSegment{};
    }
    loader_.bind(rb::core::Span<uint8_t>(bank_, kBankBytes));
    if (dataIn_.enabled() && !dataIn_.shared()) {
        // Exclusive (H4 and M3a signed, no disk on UART2): the cassette owns DATA IN from the start.
        outputs_.setLive(dataIn_, dataIn_);
        (void)outputs_.select(true, player_);  // no tape loaded yet: nothing to move
        tick_.pump(dataIn_);
        driving_ = true;
    } else if (dataIn_.enabled() && lender_ != nullptr) {
        // Shared (menu-cinta T9a.7): live only once the SIO task lends DATA IN (plan §2.4 steps 3 and 6).
        outputs_.setLive(dataIn_, dataIn_);
        tick_.lend(*lender_, dataIn_);
        driving_ = true;
    } else if (dataIn_.enabled()) {
        ESP_LOGE(kTag, "DATA IN shared with the disk but nobody lends it: not driven");
    }
#if CONFIG_RB_CAS_ENGINE_FUJINET
    if (rb::fujinet::fujiEngineChosen(true, driving_, fskEngine_.ready())) {
        rb::fujinet::setDataInPin(dataIn_.pin());
        g_fujiFlush = &dataIn_;
        rb::fujinet::setFlushOutput(&fujiFlushOutput);
        if (dataIn_.shared()) {
            fuji_.lend(*lender_, dataIn_);  // the same handover as CassetteTick (plan §2.4)
        }
        fuji_.watch(watch_);
        fujiEngine_ = true;
    }
    ESP_LOGW(kTag, "experimental FujiNet FSK engine: %s",
             fujiEngine_ ? (dataIn_.shared() ? "plays the tape (DATA IN shared with the disk)" : "plays the tape")
                         : "not used (DATA IN not driven)");
#endif
    commands_ = new (commandsStorage_) rb::cassette::CassetteCommands(
        player_, loader_, files_, rb::core::Span<rb::cassette::CasSegment>(tableA_, kSegments),
        rb::core::Span<rb::cassette::CasSegment>(tableB_, kSegments));
#if CONFIG_RB_CAS_ENGINE_FUJINET
    if (fujiEngine_) {
        commands_->showPosition(&fuji_);  // `cas status` says where the engine that plays is
    }
#endif
    player_.setCutLog(&cutLog_);  // before the loop runs: the player is its only writer
    if (xTaskCreate(&CassetteService::producerTask, "cas_load", kProducerStackBytes, this, 4, &producer_) != pdPASS) {
        producer_ = nullptr;
        commands_ = nullptr;
        release();
        ESP_LOGE(kTag, "cassette tasks could not start");
        return false;
    }
    if (xTaskCreate(&CassetteService::loopTask, "cas_loop", kLoopStackBytes, this, 5, nullptr) != pdPASS) {
        commands_ = nullptr;
        release();  // also stops the producer
        ESP_LOGE(kTag, "cassette tasks could not start");
        return false;
    }
    if (xTaskCreate(&CassetteService::cutLogTask, "cas_cuts", kCutLogStackBytes, this, kCutLogPriority, nullptr) !=
        pdPASS) {
        // Diagnosis only (issue #126): the tape plays the same; `cas status` still counts the cuts.
        ESP_LOGW(kTag, "cas: FSK cut log not printed (no task); cas status still counts them");
    }
    ESP_LOGI(kTag, "cassette ready: MOTOR %s, DATA IN %s",
             motor_.enabled() ? "on GPIO input" : "not read (M3a not signed)",
             driving_ ? "driven (UART and RMT)" : "not driven (H4 or M3a not signed)");
    return true;
}

bool CassetteService::request(const char* args, char* reply, std::size_t replySize) noexcept
{
    if (!started() || reply == nullptr || replySize == 0) {
        return false;
    }
    if (xSemaphoreTake(callers_, kReplyTimeout) != pdTRUE) {
        return false;
    }
    Request request{};
    request.sequence = ++sequence_;
    std::snprintf(request.line, sizeof request.line, "%s", args == nullptr ? "" : args);
    bool answered = false;
    if (xQueueSend(requests_, &request, kReplyTimeout) == pdTRUE) {
        // A reply to an earlier request that timed out may still arrive first: skip it.
        const TickType_t start = xTaskGetTickCount();
        Reply answer{};
        while (!answered && xTaskGetTickCount() - start < kReplyTimeout) {
            if (xQueueReceive(replies_, &answer, kReplyTimeout - (xTaskGetTickCount() - start)) != pdTRUE) {
                break;
            }
            answered = answer.sequence == request.sequence;
        }
        if (answered) {
            std::snprintf(reply, replySize, "%s", answer.text);
        }
    }
    xSemaphoreGive(callers_);
    return answered;
}

void CassetteService::loopTask(void* self)
{
    static_cast<CassetteService*>(self)->loop();
}

void CassetteService::cutLogTask(void* self)
{
    static_cast<CassetteService*>(self)->logCuts();
}

// Issue #126: prints what the player cut, at priority 1 and every 100 ms, never on the loop that plays.
// The time is the player's clock (esp_timer, ms since boot), as the log's own timestamp; the segment is
// counted from 1, as `cas status` shows it.
void CassetteService::logCuts() noexcept
{
    uint32_t lost = 0;
    uint32_t reported = 0;
    rb::cassette::FskCutEvent cut;
    for (;;) {
        while (cutLog_.take(cut, lost)) {
            ESP_LOGW(kTag, "cas: corte FSK %lu (%s) a %lu ms: segmento %lu, offset %lu, valor %lu de %lu",
                     static_cast<unsigned long>(cut.number), rb::cassette::fskCutCauseName(cut.cause),
                     static_cast<unsigned long>(cut.timeMs), static_cast<unsigned long>(cut.segment + 1),
                     static_cast<unsigned long>(cut.offset), static_cast<unsigned long>(cut.valuesPushed),
                     static_cast<unsigned long>(cut.runValues));
        }
        if (lost != reported) {
            ESP_LOGW(kTag, "cas: %lu cortes FSK sin imprimir (registro lleno); cas status los cuenta",
                     static_cast<unsigned long>(lost - reported));
            reported = lost;
        }
        vTaskDelay(kCutLogPeriod);
    }
}

void CassetteService::producerTask(void* self)
{
    static_cast<CassetteService*>(self)->produce();
}

void CassetteService::loop() noexcept
{
    Request request{};
    Reply reply{};
    for (;;) {
        // The request is a copy: a caller that gave up cannot change it underneath.
        if (xQueueReceive(requests_, &request, 0) == pdTRUE) {
            commands_->run(request.line, motor_, outputs_.wave(), rb::core::Span<char>(reply.text, sizeof reply.text));
            reply.sequence = request.sequence;
            (void)xQueueOverwrite(replies_, &reply);  // a reply nobody waits for is replaced
        }
#if CONFIG_RB_CAS_ENGINE_FUJINET
        if (fujiEngine_) {
            // Between records only: a command that changes the tape never runs while a record or a run plays.
            if (fuji_.follow(commands_->source(), commands_->generation())) {
                fskEngine_.attach(commands_->source(), &CassetteService::fujiMotorDropped, this);
            }
            if (!fuji_.tick()) {  // one step at most, the end published, the lender answered
                vTaskDelay(kLoopPeriod);
            }
            continue;
        }
#endif
        const int64_t tickUs = esp_timer_get_time();
        lastTickUs_.store(static_cast<uint32_t>(tickUs), std::memory_order_release);
        tick_.tick(static_cast<uint64_t>(tickUs));  // play, pump, publish, answer the lender
        vTaskDelay(kLoopPeriod);
    }
}

#if CONFIG_RB_CAS_ENGINE_FUJINET
// The beta's motor_dropped(): pulldown on and MOTOR low. RetroBridge reads MOTOR on GPIO36 only, and also
// stops the run when the SIO task wants DATA IN back or a request waits (FujiTapeRunner::stopNow). The
// owner's engine calls it on this task, every 100 ms while a run plays.
bool CassetteService::fujiMotorDropped(void* service)
{
    return static_cast<CassetteService*>(service)->fuji_.stopNow();
}

// Inside a step, on this task (StepWatch): `cas status` is answered at once and the step goes on; any
// other request stops the step and waits in the queue for the loop.
bool CassetteService::requestWaits() noexcept
{
    Request request{};
    if (xQueuePeek(requests_, &request, 0) != pdTRUE) {
        return false;
    }
    if (!rb::fujinet::answeredInsideAStep(request.line)) {
        return true;
    }
    if (xQueueReceive(requests_, &request, 0) == pdTRUE) {
        answer(request);
    }
    return false;
}

void CassetteService::answer(const Request& request) noexcept
{
    Reply reply{};
    commands_->run(request.line, motor_, outputs_.wave(), rb::core::Span<char>(reply.text, sizeof reply.text));
    reply.sequence = request.sequence;
    (void)xQueueOverwrite(replies_, &reply);
}
#endif

void CassetteService::produce() noexcept
{
    uint32_t steps = 0;
    for (;;) {
        if (loader_.state() != rb::cassette::LoaderState::Loading) {
            vTaskDelay(kIdlePeriod);
            continue;
        }
        (void)loader_.step();
        if (++steps % 16 == 0) {
            vTaskDelay(1);  // let the idle task run (task watchdog)
        }
    }
}

}  // namespace rb::esp
