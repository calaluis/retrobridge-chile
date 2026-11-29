#pragma once
#include <cstdint>
int64_t esp_timer_get_time();  // the fake time, in microseconds

// exp/126-uart-diag: one periodic timer, fired by hand (fake_idf::fire_timer()).
#include "esp_err.h"
typedef void (*esp_timer_cb_t)(void* arg);
typedef enum { ESP_TIMER_TASK, ESP_TIMER_ISR } esp_timer_dispatch_t;
typedef struct {
    esp_timer_cb_t callback;
    void* arg;
    esp_timer_dispatch_t dispatch_method;
    const char* name;
    bool skip_unhandled_events;
} esp_timer_create_args_t;
typedef struct fake_esp_timer* esp_timer_handle_t;
esp_err_t esp_timer_create(const esp_timer_create_args_t* args, esp_timer_handle_t* out);
esp_err_t esp_timer_start_periodic(esp_timer_handle_t timer, uint64_t period_us);
esp_err_t esp_timer_stop(esp_timer_handle_t timer);
namespace fake_idf {
bool fire_timer();  // calls the running timer's callback once; false if none runs
}
