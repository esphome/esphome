#pragma once

/*
 * OpenTherm protocol implementation. Originally taken from https://github.com/jpraus/arduino-opentherm, but
 * heavily modified to comply with ESPHome coding standards and provide better logging.
 * Original code is licensed under Creative Commons Attribution-NonCommercial-ShareAlike 4.0 International
 * Public License, which is compatible with GPLv3 license, which covers C++ part of ESPHome project.
 */

#include <cstdint>

#include "esphome/core/hal.h"

#include "opentherm.h"

#ifdef USE_ESP32
#include "driver/gptimer.h"
#endif

namespace esphome::opentherm {

/**
 * Timer-driven transport for the OpenTherm protocol.
 */
class OpenThermPolling final : public OpenTherm {
 public:
  OpenThermPolling(InternalGPIOPin *in_pin, InternalGPIOPin *out_pin, int32_t device_timeout = 800)
      : OpenTherm(in_pin, out_pin, device_timeout), timeout_counter_(-1) {}

  bool initialize() override;
  void listen() override;

#ifdef USE_ESP32
  void report_and_reset_timer_error() override;

  static bool timer_isr(gptimer_handle_t timer, const gptimer_alarm_event_data_t *edata, void *user_ctx);
#else
  static bool timer_isr(OpenThermPolling *arg);
#endif

#ifdef ESP8266
  static void esp8266_timer_isr();
#endif

 protected:
  void stop_transport() override;
  void write_frame() override;
  void abort() override;

 private:
  int32_t timeout_counter_;  // <0 no timeout

  void read_();               // data detected start reading
  void start_read_timer_();   // reading timer_ to sample at 1/5 of manchester code bit length (at 5kHz)
  void start_write_timer_();  // writing timer_ to send manchester code (at 2kHz)
  void stop_timer_();

  void bit_read_(uint8_t value);
  ProtocolErrorType verify_stop_bit_(uint8_t value);
  void write_bit_(uint8_t high, uint8_t clock);

#ifdef USE_ESP32
  gptimer_handle_t timer_handle_{nullptr};
  gptimer_alarm_config_t alarm_config_{
      .alarm_count = 0,
      .reload_count = 0,
      .flags = {.auto_reload_on_alarm = true},
  };
  esp_err_t timer_error_ = ESP_OK;
  TimerErrorType timer_error_type_ = TimerErrorType::NO_TIMER_ERROR;

  bool init_esp32_timer_();
  void start_esp32_timer_(uint64_t alarm_value);
#endif

#ifdef ESP8266
  // ESP8266 timer can accept callback with no parameters, so we have this hack to save a static instance of
  // OpenThermPolling
  static OpenThermPolling *instance;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
#endif
};

}  // namespace esphome::opentherm
