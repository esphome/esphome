#pragma once

#ifdef USE_HOST

#include <filesystem>
#include <string>
#include <utility>

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "uart_component.h"

namespace esphome::uart {

/// The USB device behind a serial port, as Linux describes it in sysfs
struct HostUsbInfo {
  uint16_t vendor_id{0};
  uint16_t product_id{0};
  uint16_t bcd_device{0};
  uint8_t interface_number{0};
  uint8_t interface_class{0};
  uint8_t port_number{0};
  std::string interface_description;
  std::string manufacturer;
  std::string product;
  std::string serial_number;
};

/// Read the USB device that the sysfs device directory of a serial port belongs to.
/// Returns false, leaving info unchanged, for a port that is not on USB.
bool read_usb_info(const std::filesystem::path &port, HostUsbInfo &info);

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
  /// Drive DTR/RTS. Returns false when the port is closed or the ioctl fails.
  bool set_modem_control(bool dtr, bool rts);
  bool get_dtr() const;
  bool get_rts() const;
  /// False when the port could not be opened or its device has been removed since
  bool is_connected() override;
  /// Identify the USB device behind the port. Returns false for a port that is not on
  /// USB, and on hosts without sysfs.
  bool get_usb_info(HostUsbInfo &info) const;
  void set_name(std::string port_name) { this->port_name_ = std::move(port_name); }

 protected:
  /// A removed USB device fails every call on its descriptor, once per loop pass while a reader polls it.
  static constexpr uint32_t PORT_ERROR_LOG_INTERVAL_MS = 60000;
  void update_error_(const std::string &error);
  int get_modem_bits_() const;
  void check_logger_conflict() override {}
  std::string port_name_;
  std::string first_error_;
  RateLimiter<PORT_ERROR_LOG_INTERVAL_MS> error_log_;
  int file_descriptor_ = -1;
  bool has_peek_{false};
  uint8_t peek_byte_;
};

}  // namespace esphome::uart
#endif  // USE_HOST
