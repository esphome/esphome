#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

#include <array>

namespace esphome::drv2605 {

enum DRV2605Register : uint8_t {
  DRV2605_REG_STATUS = 0x00,
  DRV2605_REG_MODE = 0x01,
  DRV2605_REG_LIBRARY = 0x03,
  DRV2605_REG_SEQUENCE = 0x04,
  DRV2605_REG_GO = 0x0C,
  DRV2605_REG_RATED_VOLTAGE = 0x16,
  DRV2605_REG_OD_CLAMP = 0x17,
  DRV2605_REG_CAL_COMPENSATION = 0x18,
  DRV2605_REG_CAL_BACK_EMF = 0x19,
  DRV2605_REG_FEEDBACK = 0x1A,
  DRV2605_REG_CONTROL1 = 0x1B,
};

static constexpr uint8_t DRV2605_MODE_INTERNAL_TRIGGER = 0x00;
static constexpr uint8_t DRV2605_MODE_AUTO_CALIBRATION = 0x07;
static constexpr uint8_t DRV2605_MODE_STANDBY = 0x40;
static constexpr uint8_t DRV2605_STATUS_DIAG_RESULT = 0x08;
static constexpr uint8_t DRV2605_FEEDBACK_LRA = 0x80;
static constexpr uint8_t DRV2605_FEEDBACK_BACK_EMF_GAIN = 0x03;
static constexpr uint8_t DRV2605_CONTROL1_DRIVE_TIME = 0x1F;
static constexpr uint8_t DRV2605_GO = 0x01;
// A sequence entry with this bit set waits (entry & 0x7F) x 10 ms
static constexpr uint8_t DRV2605_SEQUENCE_WAIT = 0x80;
static constexpr uint8_t DRV2605_SEQUENCE_LENGTH = 8;
static constexpr uint8_t DRV2605_MAX_EFFECT = 123;
// The device ids of the chips with the ROM effect libraries
static constexpr uint8_t DRV2605_ID = 3;
static constexpr uint8_t DRV2605L_ID = 7;
static constexpr uint32_t DRV2605_POLL_INTERVAL_MS = 20;

class DRV2605Component final : public Component, public i2c::I2CDevice {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  void set_enable_pin(GPIOPin *pin) { this->enable_pin_ = pin; }
  void set_lra(bool lra) { this->lra_ = lra; }
  void set_library(uint8_t library) { this->library_ = library; }
  // A register value of 0 is not valid, and leaves the chip's reset value
  void set_rated_voltage(uint8_t value) { this->rated_voltage_ = value; }
  void set_overdrive_clamp(uint8_t value) { this->overdrive_clamp_ = value; }
  void set_drive_time(uint8_t value) { this->drive_time_ = value; }
  void set_auto_calibrate(bool auto_calibrate) { this->auto_calibrate_ = auto_calibrate; }

  /// Plays one effect of the library, 1 to 123.
  void play_effect(uint8_t effect);
  /// Plays up to 8 entries: effects of the library, and waits (DRV2605_SEQUENCE_WAIT).
  /// A sequence asked for during calibration plays once calibration ends.
  void play_sequence(const uint8_t *data, size_t len);
  void stop();
  // True also while a sequence waits for calibration to end
  bool is_playing() const { return this->state_ == State::PLAYING || this->pending_length_ != 0; }
  bool is_calibrating() const { return this->state_ == State::CALIBRATING; }

 protected:
  enum class State : uint8_t { IDLE, CALIBRATING, PLAYING };

  bool configure_();
  void finish_calibration_();
  void finish_(bool ok);

  GPIOPin *enable_pin_{nullptr};
  uint32_t started_ms_{0};
  RateLimiter<DRV2605_POLL_INTERVAL_MS> poll_;
  std::array<uint8_t, DRV2605_SEQUENCE_LENGTH> pending_{};
  uint8_t pending_length_{0};
  State state_{State::IDLE};
  uint8_t library_{1};
  uint8_t rated_voltage_{0};
  uint8_t overdrive_clamp_{0};
  uint8_t drive_time_{0};
  uint8_t device_id_{0};
  uint8_t compensation_{0};
  uint8_t back_emf_{0};
  uint8_t back_emf_gain_{0};
  bool lra_{false};
  bool auto_calibrate_{true};
  bool calibrated_{false};
};

}  // namespace esphome::drv2605
