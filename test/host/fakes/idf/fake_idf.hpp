#pragma once
// A scripted model of the ESP-IDF calls EspDataIn makes (UART2, RMT TX, GPIO reset, logging), so
// the DATA IN driver's pin hand-over runs on the host. It records who owns the DATA IN pin and
// lets a test make any call fail. It models ownership only: no timing, no levels on the wire
// beyond "released" (mark) or "driven by a run in flight". Like ESP-IDF v6.1 on the bench (C8,
// d05bfe2): rmt_disable() of a channel already disabled fails with ESP_ERR_INVALID_STATE and logs
// an error, and rmt_tx_wait_all_done() that times out logs "flush timeout" every time.
#include <cstddef>
#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

namespace fake_idf {

enum class Owner { None, Uart, Rmt, Gpio };

struct State {
    // Who has the pin. None: unrouted (an input, not driven). Gpio: after gpio_reset_pin.
    Owner owner = Owner::None;
    int pin = -1;
    bool uartInstalled = false;
    bool rmtChannel = false;     // a TX channel exists
    bool rmtEnabled = false;
    bool rmtBusy = false;        // a transmission is in flight
    uint32_t initLevel = 0;
    uint32_t eotLevel = 0;
    void* encoderCallback = nullptr;
    void* encoderArg = nullptr;
    void* doneCallback = nullptr;  // rmt_tx_event_callbacks_t::on_trans_done
    void* doneContext = nullptr;
    std::vector<uint8_t> written;  // bytes handed to uart_write_bytes
    unsigned uartSetPinCalls = 0;
    unsigned gpioResets = 0;
    unsigned rmtNewChannels = 0;
    unsigned rmtTransmits = 0;
    unsigned errorLogs = 0;
    unsigned rmtDisableRefused = 0;  // rmt_disable() of a channel not enabled (IDF: invalid state)
    unsigned rmtWaitTimeouts = 0;    // rmt_tx_wait_all_done() that timed out (IDF: "flush timeout")
    // Scripted failures.
    bool failUartSetPin = false;
    bool failRmtNewChannel = false;
    bool failRmtEnable = false;
    bool failRmtDisable = false;    // rmt_disable() fails: the channel stays enabled, the run goes on
    bool failRmtDelChannel = false; // rmt_del_channel() fails: the channel and the pin stay the RMT's
    unsigned rmtDelChannelCalls = 0;
    unsigned rmtDelEncoderCalls = 0;
    bool failRmtDelEncoder = false;  // rmt_del_encoder() fails: nothing else changes (bench C8a, call count)
    bool failGpioReset = false;
    // Called by vTaskDelay() after the time moves (bench C8a sequence test: the RMT plays a run as time passes).
    void (*onDelay)() = nullptr;

    // --- SIO line (menu-sio-fisico T4) ------------------------------------------------------
    int64_t nowUs = 0;                   // esp_timer_get_time(); vTaskDelay, delays and reads advance it
    int uartBaud = 0;                    // uart_param_config
    int uartWordLength = -1;             // uart_param_config (the uart_word_length_t value)
    int uartParity = -1;
    int uartStopBits = -1;
    int uartBaudReadback = 0;            // > 0: uart_get_baudrate() returns it (the divisor is not exact)
    bool failUartSetBaudrate = false;    // uart_set_baudrate() fails and leaves the rate as it was
    unsigned uartSetBaudrates = 0;
    bool failUartFlush = false;          // uart_flush_input() fails and leaves the input as it was
    int uartRxFullThreshold = -1;        // uart_set_rx_full_threshold (-1: driver default, 120)
    int uartRxTimeout = -1;              // uart_set_rx_timeout (-1: driver default, 10 characters)
    int uartTxPin = -1;                  // uart_set_pin
    int uartRxPin = -1;
    std::vector<int> inputs;             // gpio_set_direction(INPUT)
    std::vector<int> pullups;            // gpio_pullup_en
    int commandPin = -1;                 // the pin gpio_get_level() reads as COMMAND
    int64_t commandLowFromUs = -1;       // COMMAND is low in [from, until)
    int64_t commandLowUntilUs = -1;
    std::vector<uint8_t> rx;             // bytes received on DATA OUT, oldest first
    std::vector<std::pair<int64_t, uint8_t>> rxAt;  // bytes still to arrive, at their time (ascending)
    bool failUartRead = false;           // uart_read_bytes() returns -1
    bool failUartWrite = false;          // uart_write_bytes() returns -1
    bool failUartInstall = false;
    unsigned uartFlushes = 0;
    unsigned uartWaitTxDone = 0;
    unsigned taskDelays = 0;

    // --- UART2 TX timing model (menu-cinta T9a.2, decision 3) --------------------------------
    // Off by default: the older tests keep their simple UART. On, it follows ESP-IDF 6.1
    // (components/esp_driver_uart/src/uart.c, release/v6.1):
    // - with a TX ring, uart_write_bytes() puts two items in a NOSPLIT ring buffer: the description
    //   (8-byte item header + uart_tx_data_t, 12 bytes on the ESP32) and the data (8 + data rounded up
    //   to 4). It blocks only while an item does not fit;
    // - the TX interrupt takes items in order: the description is returned at once, the data is copied
    //   into the FIFO and its item returned only once all of it is copied;
    // - uart_get_tx_buffer_free_size() is the driver's conservative bound for the next write, computed
    //   as uart.c does (empty ring: size - 8 - 20; otherwise from the free segments, each capped at the
    //   ring's max item size, minus 20). It is not the free room: an empty 2048 ring reads 2020, and one
    //   item in it already drops the bound to 996;
    // - without a ring, the caller copies into the 128-byte FIFO and blocks until all of it is in.
    // The shift register sends one byte every 10 bits at uartBaud; uart_wait_tx_done() waits on that.
    struct RingItem {
        int off;      // where it starts in the ring
        int len;      // what it takes: 8-byte header + payload rounded up to 4
        int data;     // payload bytes for the wire (0 for the description item)
        int copied;   // payload bytes already in the FIFO
    };
    bool txModel = false;
    int txRing = 0;                      // TX ring size (uart_driver_install's tx_buffer_size)
    std::vector<RingItem> txItems;       // items not yet returned by the interrupt, oldest first
    int txWp = 0;                        // where the next item goes
    uint64_t txBytesOut = 0;             // bytes the shift register finished sending
    int txFifo = 0;                      // bytes in the hardware FIFO (0..128)
    int64_t txShiftLeftUs = 0;           // > 0: a byte is in the shift register for this long
    bool txIsrHeld = false;              // the interrupt does not move ring -> FIFO (until released)
    bool txIsrAfterRingRead = false;     // the interrupt runs right after uart_get_tx_buffer_free_size()
    int64_t txWriteBlockedUs = 0;        // the longest single uart_write_bytes() call, in model time
    int txMaxInFlight = 0;               // most data bytes ever in ring + FIFO + shift register
    // Issue #126 (UART conformance): when set, each byte that enters the shift register is logged with the model
    // time its start bit begins and how long it lasts. Its value is written[] at the same index (FIFO order).
    struct LineByte {
        int64_t startUs;
        int64_t durUs;
    };
    bool txLineLog = false;
    std::vector<LineByte> txLine;
    // Issue #125 (fix/sio-tx-anillo): uart_wait_tx_done() as ESP-IDF 6.1 really does it (uart.c, release/v6.1):
    // done when the FIFO is empty and the TX state machine idle (uart_hal_is_tx_idle) or on TX_DONE; the TX
    // ring is never looked at. Off by default: the older tests keep the wait that also drains the ring.
    bool txWaitIdleOnly = false;
    bool txDelayPlaysLine = false;       // vTaskDelay() lets the line (and the interrupt) run for its time
    unsigned uartTxFreeReads = 0;        // uart_get_tx_buffer_free_size() calls
    unsigned uartInstalls = 0;
    unsigned uartDeletes = 0;

    // --- GPIO matrix of the DATA IN pin (menu-cinta T9a.2, Fault recovery) --------------------
    uint32_t outSel = 256;               // GPIO_FUNCn_OUT_SEL: 256 = SIG_GPIO_OUT (plain GPIO)
    bool outEnabled = false;
    bool routeForced = false;            // readOutputRoute() returns the forced values instead
    uint32_t forcedSel = 0;
    bool forcedEnabled = false;

    // --- The owner's FujiNet FSK engine (cassette-motor-fujinet) -------------------------------
    void (*onRmtWait)() = nullptr;                                  // rmt_tx_wait_all_done() calls it first
    void (*onSymbols)(const void* symbols, std::size_t count) = nullptr;  // each batch play_symbols() made
    uint32_t rmtMemBlocks = 8;           // rmt_ll_tx_get_mem_blocks(&RMT, 0)
    unsigned rmtPointerResets = 0;       // rmt_ll_tx_reset_pointer(&RMT, 0)
    int gpioLevel = -1;                  // gpio_set_level() of the DATA IN pin
    unsigned outSignalConnects = 0;      // esp_rom_gpio_connect_out_signal()
    // Issue #126: the pin's state when rmt_new_tx_channel() took it (FujiNet cf3382f: plain GPIO at mark).
    Owner ownerAtRmtNew = Owner::None;
    uint32_t outSelAtRmtNew = 0;
    int gpioLevelAtRmtNew = -1;
    unsigned heapAllocs = 0;
    unsigned heapFrees = 0;
    bool failHeap = false;               // heap_caps_malloc/calloc return nullptr

    // --- Issue #126: the RMT in model time (rmtRealTime) ----------------------------------------
    // Off by default: play_all()/play_symbols() play a run at once, as before. On: rmt_transmit() starts the run at
    // nowUs and tx_advance() (and the delays that call it) plays its symbols on the same clock as UART2's shift
    // register. The RMT memory holds mem_block_symbols symbols: filled from the encoder when the run starts and
    // refilled each time half of it has played (ping-pong). The run ends when the encoder said done and the memory
    // has played: on_trans_done at that instant. If the memory runs dry before done, the run also ends there
    // (underrun), as play_all() ends it. rmt_disable() cuts a run: no on_trans_done. play_all()/play_symbols() do
    // nothing while this is on. 1 tick = 1e6 / resolution_hz us (1 us at EspDataIn's 1 MHz); each portion's length is
    // truncated to a whole us, exact only when ticks * 1e6 / resolution_hz is a whole number.
    struct RmtSymbol {
        uint32_t ticks0;
        uint32_t level0;
        uint32_t ticks1;
        uint32_t level1;
    };
    struct RmtRun {
        int64_t startUs;
        int64_t endUs;        // -1 while in flight
        std::size_t symbols;  // symbols the encoder gave
        bool encoderDone;     // the encoder said done
        bool underrun;        // the memory ran dry before done
        bool aborted;         // rmt_disable() or rmt_del_channel() cut it
    };
    bool rmtRealTime = false;
    uint32_t rmtResolutionHz = 0;          // rmt_new_tx_channel's resolution_hz
    std::size_t rmtMemSymbols = 0;         // rmt_new_tx_channel's mem_block_symbols
    std::deque<RmtSymbol> rmtMem;          // symbols in the RMT memory, the playing one first
    int rmtPortion = 0;                    // half of the front symbol playing: 0 or 1
    int64_t rmtPortionLeftUs = -1;         // < 0: the front portion has not started
    bool rmtEncoderDone = false;
    unsigned rmtRefills = 0;               // encoder calls of a run after its first fill
    std::vector<int64_t> rmtEncoderCallUs; // model time of every encoder call (first fill included)
    std::vector<RmtRun> rmtRuns;
    std::vector<int64_t> rmtDoneUs;        // instants on_trans_done was called
    unsigned rmtTransmitWithUartBusy = 0;  // rmt_transmit() with UART2 data bytes not yet on the wire
    unsigned uartByteDuringRmt = 0;        // a UART2 byte entered the shift register while a run was in flight
};

constexpr int kTxFifo = 128;
constexpr int kRingItemHeader = 8;       // ESP-IDF ringbuf: header of every item
constexpr int kTxDescItem = 8 + 12;      // uart.c: header + uart_tx_data_t (12 bytes on the ESP32)
constexpr uint32_t kU2TxdOutIdx = 198;   // U2TXD_OUT_IDX on the ESP32
constexpr uint32_t kRmtOut0Idx = 87;     // RMT_SIG_OUT0_IDX on the ESP32

extern int g_channel;
extern int g_encoder;

State& state();
void reset();
// Plays the run in flight to its end through the encoder callback, as the RMT would, then calls
// on_trans_done from "the interrupt". Returns the number of symbols the encoder produced.
std::size_t play_all();
// The RMT consumes up to `symbols` symbols of the run in flight through the encoder callback and keeps
// transmitting: no on_trans_done unless the encoder said done (review H1 of PR #121).
std::size_t play_symbols(std::size_t symbols);
// True when DATA IN is at mark: nothing drives it low. A run in flight may drive it.
bool line_released();
// TX model: lets `us` of line time pass (the shift register sends, the interrupt refills the FIFO). With
// rmtRealTime, the RMT run in flight plays on the same clock.
void tx_advance(int64_t us);
// TX model: data bytes not yet on the wire (ring + FIFO + shift register), headers not counted.
int tx_in_flight();
bool tx_empty();
void tx_hardware_now();  // runs the interrupt and the hardware once, without time passing
// TX model: uart_get_tx_buffer_free_size() as ESP-IDF 6.1 computes it for the current ring.
int tx_free_size();
void put_item(int payload, int data);  // TX model: one ring item (blocks while it does not fit)
// rmtRealTime: rmt_transmit() starts a run with these; rmt_disable()/rmt_del_channel() cut it.
void rmt_start_run();
void rmt_abort_run();

}  // namespace fake_idf
