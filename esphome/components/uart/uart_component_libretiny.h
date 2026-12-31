#pragma once

#ifdef USE_LIBRETINY

#include <vector>
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "uart_component.h"

namespace esphome::uart {

class LibreTinyUARTComponent final : public UARTComponent, public Component {
 public:
  void setup() override;
  void dump_config() override;
#ifdef USE_UART_LOAD_SETTINGS
  void load_settings(bool dump_config) override;
  using UARTComponent::load_settings;  // also bring in the no-arg overload for convenience
#endif
  float get_setup_priority() const override { return setup_priority::BUS; }

  void write_array(const uint8_t *data, size_t len) override;

  bool peek_byte(uint8_t *data) override;
  bool read_array(uint8_t *data, size_t len) override;

  size_t available() override;
  UARTFlushResult flush() override;

  uint16_t get_config();
  /// Hardware port codegen picked from the board's pin lists.
  void set_hardware_port(int8_t port) { this->hardware_idx_ = port; }

  HardwareSerial *get_hw_serial() { return this->serial_; }
  int8_t get_hw_serial_number() { return this->hardware_idx_; }

#ifdef USE_UART_TX_BREAK
  bool set_tx_break(bool enable) override;
#endif

 protected:
  void check_logger_conflict() override;
  /// Opens the hardware port of hardware_idx_ on the given pins (PIN_INVALID = none), at setup and after a break.
  /// False without a hardware port or its SDK handle.
#ifdef USE_UART_TX_BREAK
  bool open_hardware_port_(pin_size_t tx_pin, pin_size_t rx_pin);
#else
  // one caller without the break: inlined, the build keeps its size
  ESPHOME_ALWAYS_INLINE inline bool open_hardware_port_(pin_size_t tx_pin, pin_size_t rx_pin);
#endif

  /// The port has no buffer: it failed to open, or a break holds it closed (also after a failed reopen)
  bool port_closed_() const {
#ifdef USE_UART_TX_BREAK
    if (this->tx_break_)
      return true;
#endif
    return this->is_failed();
  }

#ifdef USE_LIBRETINY_VARIANT_RTL8710B
  /// Turns RX back on after the core's configure(), which turns it off (also inside begin())
  void enable_rx_();
#endif

#if defined(USE_UART_LOAD_SETTINGS) && (defined(USE_LN882X) || defined(USE_RTL87XX))
  /// Puts framing the core does not apply back to what the port runs (LN882x: 8N1; Realtek: 7 or 8 data bits),
  /// so the getters match the port
  void keep_supported_framing_();
#endif

  HardwareSerial *serial_{nullptr};
#ifdef USE_UART_LOAD_SETTINGS
  uint32_t port_baud_rate_{0};  // the rate the hardware port runs at, for the wait before a change
#endif
  int8_t hardware_idx_{-1};
#ifdef USE_UART_TX_BREAK
  bool tx_break_{false};
#endif
};

}  // namespace esphome::uart
#endif  // USE_LIBRETINY
