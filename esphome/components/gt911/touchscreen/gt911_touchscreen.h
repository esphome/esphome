#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/components/touchscreen/touchscreen.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#ifdef GT911_BUTTON_COUNT
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/core/helpers.h"
#endif

namespace esphome::gt911 {

class GT911Touchscreen final : public touchscreen::Touchscreen, public i2c::I2CDevice {
 public:
  /// With a reset pin the chip is reset with the interrupt pin held low, which selects address 0x5D, and the
  /// rest of the setup runs from timeouts. Without one setup_internal_() runs at once.
  void setup() override;
  void dump_config() override;

  /// Set a interrupt pin (supports hardware interrupts or expander connected).
  void set_interrupt_pin(GPIOPin *pin) { this->interrupt_pin_ = pin; }

  void set_reset_pin(GPIOPin *pin) { this->reset_pin_ = pin; }
#ifdef GT911_BUTTON_COUNT
  /// Code generation adds the buttons sorted by index, so a report publishes its keys in index order.
  void add_button_binary_sensor(binary_sensor::BinarySensor *sensor, uint8_t index) {
    this->buttons_.push_back({sensor, index});
  }
#endif

 protected:
  void update_touches() override;

  void start_reset_();
  /// Reads the configuration, retrying up to MAX_SETUP_ATTEMPTS times if the chip is silent or its configuration
  /// is empty. Then sets up the interrupt and the maximum X and Y values if not already set.
  /// A silent chip on the last attempt marks the component failed; an empty configuration only logs a warning.
  /// Otherwise sets @ref setup_done_.
  void setup_internal_();
  /// @brief True once the touchscreen setup has completed.
  bool setup_done_{false};
  uint8_t attempt_{0};
#ifdef GT911_BUTTON_COUNT
  uint8_t button_state_{0xFF};  // last button state. Initial FF guarantees first update.
#endif

  GPIOPin *interrupt_pin_{nullptr};
  GPIOPin *reset_pin_{nullptr};
#ifdef GT911_BUTTON_COUNT
  struct ButtonSensor {
    binary_sensor::BinarySensor *sensor;
    uint8_t index;
  };
  StaticVector<ButtonSensor, GT911_BUTTON_COUNT> buttons_;
#endif
};

}  // namespace esphome::gt911
