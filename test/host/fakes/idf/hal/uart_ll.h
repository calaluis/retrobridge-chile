#pragma once
// Host stand-in for ESP-IDF's hal/uart_ll.h (component esp_hal_uart; see fake_idf.hpp): only the TX
// FIFO read that EspDataIn's shared mode makes (menu-cinta T9a.2, decision 3).
#include <cstdint>

struct uart_dev_t {
    int num;
    // exp/126-uart-diag: the configuration registers the TX-timeout probe reads (raw values only).
    struct Reg {
        uint32_t val;
    };
    Reg clk_div{0};
    Reg conf0{0};
    Reg idle_conf{0};
    Reg rs485_conf{0};
};
uart_dev_t* fake_uart_hw(int num);
#define UART_LL_GET_HW(num) fake_uart_hw(num)
// As ESP-IDF 6.1 (esp32): the free room in the TX FIFO, 128 - bytes waiting in it.
uint32_t uart_ll_get_txfifo_len(uart_dev_t* hw);
// exp/126-uart-diag: FIFO empty and nothing in the shift register; interrupt bits as fake_idf holds them.
bool uart_ll_is_tx_idle(uart_dev_t* hw);
uint32_t uart_ll_get_intraw_mask(uart_dev_t* hw);
uint32_t uart_ll_get_intr_ena_status(uart_dev_t* hw);
