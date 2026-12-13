#pragma once

#include <array>
#include <cmath>

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/components/i2c/i2c.h"
#ifdef USE_NUMBER
#include "esphome/components/number/number.h"
#endif
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif

namespace esphome::m5stack_unit_4encoder_motor {

// I2C register map, from M5Stack's M5Unit-EncoderMotor-Driver library and the unit's firmware
// (https://github.com/m5stack/M5Unit-EncoderMotor-Driver-Internal-FW). Multi-byte values are little-endian.
enum : uint8_t {
  REG_PWM_DUTY = 0x20,         // 1B per motor, int8 -127 to 127
  REG_ENCODER = 0x30,          // 4B per motor, int32 pulse count
  REG_SPEED = 0x40,            // 1B per motor, read only, int8 pulses per 20 ms
  REG_CONFIG = 0x50,           // CONFIG_SIZE bytes per motor, 0x10 apart
  REG_MOTOR_CURRENT = 0x90,    // 4B, read only, float amperes drawn by the whole unit
  REG_VIN_MILLIVOLTS = 0xB2,   // 2B, read only, uint16
  REG_RGB = 0xC0,              // blue, green, red, one unused byte, then the brightness
  REG_ENCODER_MODE = 0xD0,     // 1B, kept in the unit's flash; a change restarts the unit
  REG_SOFT_START_STOP = 0xD1,  // 1B, bit n for motor n, kept in the unit's flash
};

// Offsets in a motor's REG_CONFIG block
enum : uint8_t {
  CONFIG_MODE = 0,
  CONFIG_POSITION_PID = 1,  // kp, ki, kd
  CONFIG_POSITION_TARGET = 4,
  CONFIG_POSITION_MAX_SPEED = 8,
  CONFIG_SPEED_PID = 9,  // kp, ki, kd
  CONFIG_SPEED_TARGET = 12,
  CONFIG_SIZE = 13,
};

static constexpr uint8_t MOTOR_COUNT = 4;

// Values are the unit's mode byte
enum class MotorMode : uint8_t {
  MOTOR_MODE_PWM = 0,
  MOTOR_MODE_POSITION = 1,
  MOTOR_MODE_SPEED = 2,
  MOTOR_MODE_UNUSED = 0xFF,  // not configured, left as the unit has it
};
enum class EncoderMode : uint8_t {
  ENCODER_MODE_AB = 0,
  ENCODER_MODE_BA = 1,
  ENCODER_MODE_UNCHANGED = 0xFF,
};

/// Hub for one M5Stack Unit 4EncoderMotor Driver (U233): four DC motors with encoders.
class M5StackUnit4EncoderMotor final : public i2c::I2CDevice, public PollingComponent {
 public:
  explicit M5StackUnit4EncoderMotor(uint8_t soft_start_mask) : soft_start_mask_(soft_start_mask) {}

  void setup() override;
  void update() override;
  void dump_config() override;

  void set_encoder_mode(EncoderMode mode) { this->encoder_mode_ = mode; }
  /// The PID gains are those of the mode's loop; max_speed is used in position mode only.
  void configure_motor(uint8_t motor, MotorMode mode, uint8_t kp, uint8_t ki, uint8_t kd, int8_t max_speed) {
    this->motors_[motor] = {{kp, ki, kd}, max_speed, mode};
  }

  /// Send the target of the motor's mode, rounded: PWM duty or speed (-127 to 127), or position in encoder pulses.
  /// On success, publish the value sent on the motor's number. False when the write failed, setup failed, or the
  /// unit is restarting; a value given before or during a restart is sent again once the unit is back.
  bool write_target(uint8_t motor, float value);
  /// Like write_target(), the last colour is sent again after a restart.
  bool write_rgb(uint8_t red, uint8_t green, uint8_t blue);

#ifdef USE_SENSOR
  SUB_SENSOR(current)
  SUB_SENSOR(voltage)
  void set_motor_speed_sensor(uint8_t motor, sensor::Sensor *sensor) { this->speed_sensors_[motor] = sensor; }
  void set_motor_encoder_sensor(uint8_t motor, sensor::Sensor *sensor) { this->encoder_sensors_[motor] = sensor; }
#endif
#ifdef USE_NUMBER
  void set_target_number(uint8_t motor, number::Number *number) { this->target_numbers_[motor] = number; }
#endif

 protected:
  struct MotorConfig {
    uint8_t pid[3];
    int8_t max_speed;
    MotorMode mode{MotorMode::MOTOR_MODE_UNUSED};
  };

  void poll_restart_();
  void replay_writes_();
  void setup_motors_();
  bool setup_motor_(uint8_t motor);
  /// False after a failed setup, and while the unit restarts with a new encoder mode, when it would drop writes.
  bool accepts_writes_() const { return !this->is_failed() && this->restart_polls_left_ == 0; }

#ifdef USE_SENSOR
  std::array<sensor::Sensor *, MOTOR_COUNT> speed_sensors_{};
  std::array<sensor::Sensor *, MOTOR_COUNT> encoder_sensors_{};
#endif
#ifdef USE_NUMBER
  std::array<number::Number *, MOTOR_COUNT> target_numbers_{};
#endif
  std::array<MotorConfig, MOTOR_COUNT> motors_{};
  // Last values written, sent again after the unit restarts with a new encoder mode; NAN when never written
  std::array<float, MOTOR_COUNT> last_targets_{NAN, NAN, NAN, NAN};
  std::array<uint8_t, 3> last_rgb_{};  // red, green, blue
  const uint8_t soft_start_mask_;
  // Non-zero while waiting for the unit to restart with a new encoder mode
  uint8_t restart_polls_left_{0};
  EncoderMode encoder_mode_{EncoderMode::ENCODER_MODE_UNCHANGED};
};

}  // namespace esphome::m5stack_unit_4encoder_motor
