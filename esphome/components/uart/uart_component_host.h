#pragma once

#ifdef USE_HOST

#include <utility>

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "uart_component.h"

namespace esphome::uart {

class HostUartComponent final : public UARTComponent, public Component {
 public:
  ~HostUartComponent();
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::BUS; }
  void write_array(const uint8_t *data, size_t len) override;
  bool peek_byte(uint8_t *data) override;
  bool read_array(uint8_t *data, size_t len) override;
  size_t available() override;
  UARTFlushResult flush() override;
  /// Apply the current baud rate, data bits, parity and stop bits to the open port. Flow control is ignored.
  void load_settings(bool dump_config) override;
  using UARTComponent::load_settings;  // also bring in the no-arg overload for convenience
  bool settings_applied() const override { return this->settings_applied_; }
  /// Drive DTR/RTS. Returns false when the port is closed or the ioctl fails.
  bool set_modem_control(bool dtr, bool rts);
  bool get_dtr() const;
  bool get_rts() const;
  void set_name(std::string port_name) { this->port_name_ = std::move(port_name); }

 protected:
  /// A removed USB device fails every call on its descriptor, once per loop pass while a reader polls it.
  static constexpr uint32_t PORT_ERROR_LOG_INTERVAL_MS = 60000;
  void update_error_(const std::string &error);
  bool apply_settings_();
  /// Not rate limited like update_error_(), since settings are only applied on request. Always returns false.
  bool settings_error_(const char *error);
  int get_modem_bits_() const;
  void check_logger_conflict() override {}
  std::string port_name_;
  std::string first_error_;
  RateLimiter<PORT_ERROR_LOG_INTERVAL_MS> error_log_;
  int file_descriptor_ = -1;
  bool has_peek_{false};
  bool settings_applied_{false};
  uint8_t peek_byte_;
};

}  // namespace esphome::uart
#endif  // USE_HOST
