#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/components/touchscreen/touchscreen.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::chsc6540 {

ESPHOME_LOG_TAG(TAG, "chsc6540.touchscreen");

// Touch report: 7 bytes read from register 0x00.
//   [2] point count (low nibble; the chip reports at most one point)
//   [3] high nibble: event (0 = down, 8 = contact, 4 = lift); low nibble: X[11:8]
//   [4] X[7:0]
//   [5] low nibble: Y[11:8]
//   [6] Y[7:0]
// The chip keeps the last coordinates after a lift; only the point count says a finger is down.
static const uint8_t CHSC6540_REG_REPORT = 0x00;
static const uint8_t CHSC6540_REPORT_LEN = 7;
static const uint8_t CHSC6540_REPORT_POINTS = 2;
static const uint8_t CHSC6540_REPORT_X_HIGH = 3;
static const uint8_t CHSC6540_REPORT_X_LOW = 4;
static const uint8_t CHSC6540_REPORT_Y_HIGH = 5;
static const uint8_t CHSC6540_REPORT_Y_LOW = 6;
static const uint8_t CHSC6540_REG_CHIP_ID = 0xA7;

class CHSC6540Touchscreen final : public touchscreen::Touchscreen, public i2c::I2CDevice {
 public:
  void setup() override;
  void update_touches() override;
  void dump_config() override;

  void set_interrupt_pin(InternalGPIOPin *pin) { this->interrupt_pin_ = pin; }
  void set_reset_pin(GPIOPin *pin) { this->reset_pin_ = pin; }

 protected:
  void continue_setup_();

  InternalGPIOPin *interrupt_pin_{};
  GPIOPin *reset_pin_{};
};

}  // namespace esphome::chsc6540
