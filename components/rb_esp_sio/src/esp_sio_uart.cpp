#include "rb/esp/esp_sio_uart.hpp"

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/uart_ll.h"
#include "rb/core/uart2_activity.hpp"
#include "soc/soc_caps.h"

namespace rb::esp {

namespace {
// The SIO task is the only writer of the failure counters (review of PR #124, H1): load and store.
void bump(std::atomic<uint32_t>& counter) noexcept
{
    counter.store(counter.load(std::memory_order_relaxed) + 1, std::memory_order_release);
}


constexpr const char* kTag = "rb_sio_line";
constexpr uart_port_t kUart = UART_NUM_2;
constexpr uint32_t kFinePollUs = 50;
constexpr uint32_t kBaudTolerancePct = 2;  // the ESP32's divisor does not give 19200 exactly

// exp/126-uart-diag step 3: the two trace slots (one UART2, one EspSioUart).
rb::esp::TxTrace g_traces[2];

void traceTick(void* self) { static_cast<rb::esp::EspSioUart*>(self)->sampleTrace(); }

uint32_t ticksFor(uint32_t timeoutUs) noexcept { return pdMS_TO_TICKS((timeoutUs + 999u) / 1000u); }

}  // namespace

bool EspSioUart::begin() noexcept
{
    if (ready_) {
        return true;
    }
    uart_config_t config{};
    config.baud_rate = static_cast<int>(rb::sio::SioLineTransport::kBaud);
    config.data_bits = UART_DATA_8_BITS;
    config.parity = UART_PARITY_DISABLE;
    config.stop_bits = UART_STOP_BITS_1;
    config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    config.source_clk = UART_SCLK_DEFAULT;
    if (gpio_set_direction(static_cast<gpio_num_t>(pins_.command), GPIO_MODE_INPUT) != ESP_OK) {
        ESP_LOGE(kTag, "COMMAND (GPIO%d) not set as input", pins_.command);
        return false;
    }
    if (uart_driver_install(kUart, kUartRxBuffer, txRing_, 0, nullptr, 0) != ESP_OK) {
        ESP_LOGE(kTag, "UART2 driver not installed: SIO line off");
        return false;
    }
    // Each received byte goes to the driver at once. With the defaults (120 bytes, or 10 idle characters,
    // ~5.2 ms at 19200) a 5-byte command frame reached uart_read_bytes after kFrameReadUs: every frame was
    // short and the 65XE never got an answer (menu-sio bench on the 65XE, 2026-11-21: 168 short, 0 frames).
    if (uart_param_config(kUart, &config) != ESP_OK || uart_set_rx_full_threshold(kUart, 1) != ESP_OK ||
        uart_set_rx_timeout(kUart, 1) != ESP_OK ||
        uart_set_pin(kUart, pins_.dataIn, pins_.dataOut, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK ||
        gpio_pullup_en(static_cast<gpio_num_t>(pins_.dataOut)) != ESP_OK) {
        (void)uart_driver_delete(kUart);
        ESP_LOGE(kTag, "UART2 not set on GPIO%d/GPIO%d: SIO line off", pins_.dataIn, pins_.dataOut);
        return false;
    }
    ready_ = true;
    size_t emptyFree = 0;  // exp/126-uart-diag: the ring's bound when empty, for the probe
    ringFreeEmpty_ = txRing_ > 0 && uart_get_tx_buffer_free_size(kUart, &emptyFree) == ESP_OK
                         ? static_cast<int32_t>(emptyFree)
                         : -1;
    if (traceTimer_ == nullptr) {
        esp_timer_create_args_t args{};
        args.callback = &traceTick;
        args.arg = this;
        args.dispatch_method = ESP_TIMER_TASK;
        args.name = "rb_tx_trace";
        esp_timer_handle_t timer = nullptr;
        if (esp_timer_create(&args, &timer) == ESP_OK) {
            traceTimer_ = timer;
        }
    }
    ESP_LOGI(kTag, "SIO line: UART2 19200 TX GPIO%d RX GPIO%d, COMMAND GPIO%d", pins_.dataIn, pins_.dataOut,
             pins_.command);
    return true;
}

void EspSioUart::end() noexcept
{
    if (ready_) {
        (void)uart_driver_delete(kUart);
        ready_ = false;
        parked_ = false;
        failures_.parkedNow.store(0, std::memory_order_release);
    }
}

bool EspSioUart::park() noexcept
{
    // Plan §2.4 step 1: the disk's last answer must be out before the cassette may drive GPIO21.
    if (!ready_ || uart_wait_tx_done(kUart, 0) != ESP_OK) {
        return false;
    }
    parked_ = true;
    failures_.parkedNow.store(1, std::memory_order_release);  // issue #125
    return true;
}

bool EspSioUart::resume() noexcept
{
    if (!ready_) {
        return false;
    }
    // Plan «Reanudar el disco»: the cassette gave GPIO21 back; the line must be the disk's again.
    const uint32_t baud = rb::sio::SioLineTransport::kBaud;
    uint32_t actual = 0;
    if (uart_set_baudrate(kUart, baud) != ESP_OK || uart_get_baudrate(kUart, &actual) != ESP_OK ||
        actual * 100u < baud * (100u - kBaudTolerancePct) || actual * 100u > baud * (100u + kBaudTolerancePct)) {
        return false;
    }
    uart_word_length_t bits{};
    uart_parity_t parity{};
    uart_stop_bits_t stop{};
    if (uart_get_word_length(kUart, &bits) != ESP_OK || bits != UART_DATA_8_BITS ||
        uart_get_parity(kUart, &parity) != ESP_OK || parity != UART_PARITY_DISABLE ||
        uart_get_stop_bits(kUart, &stop) != ESP_OK || stop != UART_STOP_BITS_1) {
        return false;
    }
    if (!flushed()) {  // what came in at the tape's rate is garbage for the disk (review of PR #107)
        return false;
    }
    parked_ = false;
    failures_.parkedNow.store(0, std::memory_order_release);
    return true;
}

bool EspSioUart::commandHigh() const noexcept { return gpio_get_level(static_cast<gpio_num_t>(pins_.command)) != 0; }

bool EspSioUart::dataOutHigh() const noexcept { return gpio_get_level(static_cast<gpio_num_t>(pins_.dataOut)) != 0; }

bool EspSioUart::waitCommandLevel(bool asserted, uint32_t timeoutUs)
{
    const int64_t start = esp_timer_get_time();
    for (;;) {
        if (commandHigh() != asserted) {
            return true;
        }
        const int64_t elapsed = esp_timer_get_time() - start;
        if (elapsed >= static_cast<int64_t>(timeoutUs)) {
            return false;
        }
        const int64_t remaining = static_cast<int64_t>(timeoutUs) - elapsed;
        if (remaining >= 1000) {
            vTaskDelay(1);  // a tick: other tasks (and the idle task's watchdog) run
        } else {
            esp_rom_delay_us(remaining < kFinePollUs ? static_cast<uint32_t>(remaining) : kFinePollUs);
        }
    }
}

rb::core::Result<std::size_t> EspSioUart::read(rb::core::Span<uint8_t> out, uint32_t timeoutUs)
{
    if (!ready_) {
        return rb::core::Failure{rb::core::ErrorCode::TransportError};
    }
    if (parked_) {  // the tape owns DATA IN: no frame is the disk's; wait as a read would, take nothing
        bump(failures_.readsWhileParked);  // issue #125: a short frame upstream, counted here
        vTaskDelay(ticksFor(timeoutUs));
        return std::size_t{0};
    }
    const int n = uart_read_bytes(kUart, out.data(), static_cast<uint32_t>(out.size()), ticksFor(timeoutUs));
    if (n < 0) {
        return rb::core::Failure{rb::core::ErrorCode::TransportError};
    }
    return static_cast<std::size_t>(n);
}

rb::core::Result<void> EspSioUart::write(rb::core::Span<const uint8_t> bytes)
{
    if (!ready_ || parked_) {  // parked: never transmit over the tape
        bump(failures_.notReady);
        failures_.lastBytes.store(static_cast<uint32_t>(bytes.size()), std::memory_order_release);
        return rb::core::Failure{rb::core::ErrorCode::TransportError};
    }
    writesStarted_.store(writesStarted_.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    const int64_t start = esp_timer_get_time();
    // exp/126-uart-diag step 3: pick a free slot for a traced-size write (no wait, no log).
    uint32_t slot = 2;
    if (bytes.size() >= kTraceMinBytes && traceTimer_ != nullptr) {
        for (uint32_t i = 0; i < 2 && slot == 2; ++i) {
            if (traceBusy_[i].load(std::memory_order_acquire) == 0) {
                slot = i;
            }
        }
        if (slot == 2 || traceSampling_.load(std::memory_order_acquire) != 2) {
            slot = 2;
            traceSkipped_.store(traceSkipped_.load(std::memory_order_relaxed) + 1, std::memory_order_release);
        } else {
            traceBusy_[slot].store(1, std::memory_order_relaxed);
            TxTrace& t = g_traces[slot];
            t.bytes = static_cast<uint32_t>(bytes.size());
            t.lineUs = rb::sio::SioLineTransport::byteTimeUs(bytes.size());
            t.ok = false;
            t.full = false;
            t.count = 0;
            t.callbackMaxUs = 0;
            t.dataInWritesAtEntry =
                static_cast<uint16_t>(rb::core::g_uart2Activity.dataInWrites.load(std::memory_order_relaxed));
            t.dataInWaitsAtEntry =
                static_cast<uint16_t>(rb::core::g_uart2Activity.dataInWaits.load(std::memory_order_relaxed));
        }
    }
    const int n = uart_write_bytes(kUart, bytes.data(), bytes.size());
    if (slot < 2) {
        const int64_t returned = esp_timer_get_time();
        TxTrace& t = g_traces[slot];
        t.writeReturnUs = static_cast<uint32_t>(returned - start);
        takeSample(t, t.writeReturnUs);  // sample 0, before the timer exists for this trace
        traceEntryUs_ = start;
        traceSampling_.store(slot, std::memory_order_release);
        (void)esp_timer_start_periodic(static_cast<esp_timer_handle_t>(traceTimer_), kTracePeriodUs);
        t.timerStartCostUs = static_cast<uint32_t>(esp_timer_get_time() - returned);
    }
    const uint32_t lineMs = (rb::sio::SioLineTransport::byteTimeUs(bytes.size()) + 999u) / 1000u;
    const bool written = n == static_cast<int>(bytes.size());
    const bool done = written && uart_wait_tx_done(kUart, pdMS_TO_TICKS(lineMs + kTxDoneMarginMs)) == ESP_OK;
    if (slot < 2) {
        g_traces[slot].waitEndUs = static_cast<uint32_t>(esp_timer_get_time() - start);
        g_traces[slot].ok = written && done;
        traceWriteDone_[slot].store(1, std::memory_order_release);
    }
    const uint32_t tookMs = static_cast<uint32_t>((esp_timer_get_time() - start) / 1000);
    if (tookMs > failures_.maxWriteMs.load(std::memory_order_relaxed)) {
        failures_.maxWriteMs.store(tookMs, std::memory_order_release);
    }
    if (written && !done) {
        captureTxTimeout(start, esp_timer_get_time(), static_cast<uint32_t>(bytes.size()), lineMs);
    }
    if (!written || !done) {
        bump(written ? failures_.txNotDone : failures_.shortWrite);
        failures_.lastBytes.store(static_cast<uint32_t>(bytes.size()), std::memory_order_release);
        failures_.lastWaitMs.store(tookMs, std::memory_order_release);
        return rb::core::Failure{rb::core::ErrorCode::TransportError};
    }
    return {};
}

void EspSioUart::captureTxTimeout(int64_t startUs, int64_t nowUs, uint32_t bytes, uint32_t lineMs) noexcept
{
    if (probeState_.load(std::memory_order_acquire) != 0) {
        probeDropped_.store(probeDropped_.load(std::memory_order_relaxed) + 1, std::memory_order_release);
        return;
    }
    uart_dev_t* hw = UART_LL_GET_HW(kUart);
    TxTimeoutProbe& p = probe_;
    p = TxTimeoutProbe{};
    p.intRaw = uart_ll_get_intraw_mask(hw);
    p.intEna = uart_ll_get_intr_ena_status(hw);
    p.clkDiv = hw->clk_div.val;
    p.conf0 = hw->conf0.val;
    p.idleConf = hw->idle_conf.val;
    p.rs485Conf = hw->rs485_conf.val;
    p.fifoBytes = SOC_UART_FIFO_LEN - uart_ll_get_txfifo_len(hw);
    p.txIdle = uart_ll_is_tx_idle(hw);
    size_t free = 0;
    p.ringFree =
        txRing_ > 0 && uart_get_tx_buffer_free_size(kUart, &free) == ESP_OK ? static_cast<int32_t>(free) : -1;
    p.ringFreeEmpty = ringFreeEmpty_;
    p.txRing = txRing_;
    p.number = failures_.txNotDone.load(std::memory_order_relaxed) + 1;
    p.bytes = bytes;
    p.lineMs = lineMs;
    p.elapsedUs = static_cast<uint32_t>(nowUs - startUs);
    probeWritesAtCapture_ = writesStarted_.load(std::memory_order_relaxed);
    probeTimeoutUs_ = nowUs;
    probeState_.store(1, std::memory_order_release);
}

bool EspSioUart::pollTxTimeout(TxTimeoutProbe& out) noexcept
{
    if (probeState_.load(std::memory_order_acquire) != 1) {
        return false;
    }
    const int64_t now = esp_timer_get_time();
    uart_dev_t* hw = UART_LL_GET_HW(kUart);
    size_t free = 0;
    const bool ringEmpty = txRing_ == 0 || (uart_get_tx_buffer_free_size(kUart, &free) == ESP_OK &&
                                            static_cast<int32_t>(free) == ringFreeEmpty_);
    TxTimeoutProbe::After after = TxTimeoutProbe::After::Pending;
    if (writesStarted_.load(std::memory_order_acquire) != probeWritesAtCapture_) {
        after = TxTimeoutProbe::After::Overtaken;  // another write() began: what follows is not this one's
    } else if (ringEmpty && uart_ll_get_txfifo_len(hw) == SOC_UART_FIFO_LEN && uart_ll_is_tx_idle(hw)) {
        after = TxTimeoutProbe::After::Idle;
    } else if (now - probeTimeoutUs_ >= static_cast<int64_t>(kProbeGiveUpMs) * 1000) {
        after = TxTimeoutProbe::After::StillBusy;
    }
    if (after == TxTimeoutProbe::After::Pending) {
        return false;
    }
    out = probe_;
    out.after = after;
    out.afterUs = static_cast<uint32_t>(now - probeTimeoutUs_);
    out.dropped = probeDropped_.load(std::memory_order_acquire);
    probeState_.store(0, std::memory_order_release);
    return true;
}

void EspSioUart::takeSample(TxTrace& trace, uint32_t atUs) noexcept
{
    if (trace.count >= kTxTraceSamples) {
        trace.full = true;
        return;
    }
    uart_dev_t* hw = UART_LL_GET_HW(kUart);
    TxSample& s = trace.samples[trace.count];
    s.atUs = atUs;
    s.fifo = static_cast<uint8_t>(SOC_UART_FIFO_LEN - uart_ll_get_txfifo_len(hw));
    size_t free = 0;
    const bool ringEmpty = txRing_ == 0 || (uart_get_tx_buffer_free_size(kUart, &free) == ESP_OK &&
                                            static_cast<int32_t>(free) == ringFreeEmpty_);
    s.flags = static_cast<uint8_t>((uart_ll_is_tx_idle(hw) ? kSampleTxIdle : 0) | (ringEmpty ? kSampleRingEmpty : 0));
    s.dataInWrites = static_cast<uint16_t>(rb::core::g_uart2Activity.dataInWrites.load(std::memory_order_relaxed));
    s.dataInWaits = static_cast<uint16_t>(rb::core::g_uart2Activity.dataInWaits.load(std::memory_order_relaxed));
    ++trace.count;
}

void EspSioUart::sampleTrace() noexcept
{
    const uint32_t slot = traceSampling_.load(std::memory_order_acquire);
    if (slot >= 2) {
        return;
    }
    const int64_t began = esp_timer_get_time();
    TxTrace& t = g_traces[slot];
    const uint32_t atUs = static_cast<uint32_t>(began - traceEntryUs_);
    takeSample(t, atUs);
    const TxSample& last = t.samples[t.count - 1];
    const bool idleAndEmpty = (last.flags & kSampleTxIdle) != 0 && (last.flags & kSampleRingEmpty) != 0;
    const bool end = (idleAndEmpty && t.count > 1) || t.full || atUs >= kTraceMaxUs;
    const uint32_t cost = static_cast<uint32_t>(esp_timer_get_time() - began);
    t.callbackMaxUs = cost > t.callbackMaxUs ? cost : t.callbackMaxUs;
    if (end) {
        (void)esp_timer_stop(static_cast<esp_timer_handle_t>(traceTimer_));
        traceSampling_.store(2, std::memory_order_release);
        traceSamplerDone_[slot].store(1, std::memory_order_release);
    }
}

const TxTrace* EspSioUart::completedTxTrace() noexcept
{
    for (uint32_t i = 0; i < 2; ++i) {
        if (traceBusy_[i].load(std::memory_order_acquire) == 1 &&
            traceWriteDone_[i].load(std::memory_order_acquire) == 1 &&
            traceSamplerDone_[i].load(std::memory_order_acquire) == 1) {
            return &g_traces[i];
        }
    }
    return nullptr;
}

void EspSioUart::releaseTxTrace(const TxTrace* trace) noexcept
{
    for (uint32_t i = 0; i < 2; ++i) {
        if (trace == &g_traces[i]) {
            traceWriteDone_[i].store(0, std::memory_order_relaxed);
            traceSamplerDone_[i].store(0, std::memory_order_relaxed);
            traceBusy_[i].store(0, std::memory_order_release);
        }
    }
}

void EspSioUart::flushInput() { (void)flushed(); }

bool EspSioUart::flushed() noexcept { return ready_ && uart_flush_input(kUart) == ESP_OK; }

void EspSioUart::idleLine()
{
    // The UART rests at mark after the last stop bit: DATA IN is released once
    // nothing is left to send.
    if (ready_ && !parked_) {  // parked: the bytes going out are the tape's
        (void)uart_wait_tx_done(kUart, pdMS_TO_TICKS(kTxDoneMarginMs));
    }
}

}  // namespace rb::esp
