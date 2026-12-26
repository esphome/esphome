#include "m5stack_unit_4encoder_motor.h"

#include <cmath>
#include <cstring>

#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

namespace esphome::m5stack_unit_4encoder_motor {

ESPHOME_LOG_TAG(TAG, "m5stack_unit_4encoder_motor");

// Indexed by the MotorMode value; anything past "Speed" reads as "Unused"
PROGMEM_STRING_TABLE(MotorModeStrings, "PWM", "Position", "Speed", "Unused");

// After a new encoder mode, the unit saves it to its flash and restarts. Its bootloader then waits 500 ms and acks
// writes without applying them, so setup resumes only once the application reads back the new mode.
static constexpr uint32_t ENCODER_MODE_RESTART_MS = 700;
static constexpr uint32_t ENCODER_MODE_POLL_MS = 100;
static constexpr uint8_t ENCODER_MODE_POLLS = 30;
static constexpr uint32_t RESTART_ID = 0;

static constexpr uint8_t config_reg(uint8_t motor, uint8_t offset) { return REG_CONFIG + motor * 0x10 + offset; }

void M5StackUnit4EncoderMotor::setup() {
  if (this->encoder_mode_ != EncoderMode::ENCODER_MODE_UNCHANGED) {
    uint8_t current;
    if (!this->setup_check(this->read_byte(REG_ENCODER_MODE, &current)))
      return;
    // Only a change is written, so the unit's flash is written and the unit restarted once per change of the setting
    if (current != static_cast<uint8_t>(this->encoder_mode_)) {
      if (!this->setup_check(this->write_byte(REG_ENCODER_MODE, static_cast<uint8_t>(this->encoder_mode_))))
        return;
      this->restart_polls_left_ = ENCODER_MODE_POLLS;
      this->stop_poller();
      this->set_timeout(RESTART_ID, ENCODER_MODE_RESTART_MS, [this]() {
        this->set_interval(RESTART_ID, ENCODER_MODE_POLL_MS, [this]() { this->poll_restart_(); });
      });
      return;
    }
  }
  this->setup_motors_();
}

void M5StackUnit4EncoderMotor::poll_restart_() {
  uint8_t current;
  if (this->read_byte(REG_ENCODER_MODE, &current) && current == static_cast<uint8_t>(this->encoder_mode_)) {
    this->cancel_interval(RESTART_ID);
    this->restart_polls_left_ = 0;
    this->setup_motors_();
    this->replay_writes_();
  } else if (--this->restart_polls_left_ == 0) {
    this->cancel_interval(RESTART_ID);
    this->mark_failed(LOG_STR("The unit did not restart with the new encoder mode"));
  }
}

// The restart lost the LED colour, including one written before setup() by a light restored at boot, and writes made
// while the unit restarted were dropped; setup_motors_() has set the motors' modes, so the targets apply on top.
void M5StackUnit4EncoderMotor::replay_writes_() {
  for (uint8_t motor = 0; motor < MOTOR_COUNT; motor++) {
    if (!std::isnan(this->last_targets_[motor]))
      this->write_target(motor, this->last_targets_[motor]);
  }
  // Black is what the LED shows after the restart, and is not sent when no light is configured
  if (this->last_rgb_[0] != 0 || this->last_rgb_[1] != 0 || this->last_rgb_[2] != 0)
    this->write_rgb(this->last_rgb_[0], this->last_rgb_[1], this->last_rgb_[2]);
}

void M5StackUnit4EncoderMotor::setup_motors_() {
  // Only the configured motors' soft start bits are changed, and the unit writes its flash only when the value changes
  uint8_t configured = 0;
  for (uint8_t motor = 0; motor < MOTOR_COUNT; motor++) {
    if (this->motors_[motor].mode != MotorMode::MOTOR_MODE_UNUSED)
      configured |= 1 << motor;
  }
  if (configured != 0) {
    uint8_t soft_start;
    if (!this->setup_check(this->read_byte(REG_SOFT_START_STOP, &soft_start)))
      return;
    const uint8_t wanted = (soft_start & ~configured) | this->soft_start_mask_;
    if (wanted != soft_start && !this->setup_check(this->write_byte(REG_SOFT_START_STOP, wanted)))
      return;
  }
  for (uint8_t motor = 0; motor < MOTOR_COUNT; motor++) {
    if ((configured & (1 << motor)) != 0 &&
        !this->setup_check(this->setup_motor_(motor), LOG_STR("Failed to configure a motor")))
      return;
  }

#ifdef USE_SENSOR
  bool has_sensor = this->current_sensor_ != nullptr || this->voltage_sensor_ != nullptr;
  for (uint8_t motor = 0; motor < MOTOR_COUNT; motor++)
    has_sensor |= this->speed_sensors_[motor] != nullptr || this->encoder_sensors_[motor] != nullptr;
  if (has_sensor) {
    this->start_poller();
    return;
  }
#endif
  // Without a sensor there is nothing to poll
  this->stop_poller();
}

// The unit keeps driving its motors across an ESP reboot, so a motor already in its configured mode keeps its target
// and the number starts from it. A motor that changes mode starts stopped, or holding its position.
bool M5StackUnit4EncoderMotor::setup_motor_(uint8_t motor) {
  const MotorConfig &config = this->motors_[motor];
  uint8_t block[CONFIG_SIZE];
  if (!this->read_bytes(config_reg(motor, 0), block, sizeof(block)))
    return false;
  const bool keep_target = block[CONFIG_MODE] == static_cast<uint8_t>(config.mode);
  float target;
  if (config.mode == MotorMode::MOTOR_MODE_PWM) {
    uint8_t duty = 0;
    if (keep_target && !this->read_byte(REG_PWM_DUTY + motor, &duty))
      return false;
    target = static_cast<int8_t>(duty);
  } else if (config.mode == MotorMode::MOTOR_MODE_SPEED) {
    std::memcpy(&block[CONFIG_SPEED_PID], config.pid, sizeof(config.pid));
    if (!keep_target)
      block[CONFIG_SPEED_TARGET] = 0;
    target = static_cast<int8_t>(block[CONFIG_SPEED_TARGET]);
  } else {
    std::memcpy(&block[CONFIG_POSITION_PID], config.pid, sizeof(config.pid));
    block[CONFIG_POSITION_MAX_SPEED] = static_cast<uint8_t>(config.max_speed);
    if (!keep_target && !this->read_bytes(REG_ENCODER + motor * 4, &block[CONFIG_POSITION_TARGET], 4))
      return false;
    target = encode_value_le<int32_t>(&block[CONFIG_POSITION_TARGET]);
  }
  block[CONFIG_MODE] = static_cast<uint8_t>(config.mode);
  if (!this->write_bytes(config_reg(motor, 0), block, sizeof(block)))
    return false;
  // Cleared only once the mode is PWM: until then the previous mode's loop keeps writing the duty
  if (config.mode == MotorMode::MOTOR_MODE_PWM && !keep_target && !this->write_byte(REG_PWM_DUTY + motor, 0))
    return false;
#ifdef USE_NUMBER
  PUBLISH_STATE(this->target_numbers_[motor], target);
#endif
  return true;
}

void M5StackUnit4EncoderMotor::update() {
  bool ok = true;
#ifdef USE_SENSOR
  uint8_t data[4];
  for (uint8_t motor = 0; motor < MOTOR_COUNT; motor++) {
    if (sensor::Sensor *speed = this->speed_sensors_[motor]; speed != nullptr) {
      if (this->read_byte(REG_SPEED + motor, data)) {
        speed->publish_state(static_cast<int8_t>(data[0]));
      } else {
        ok = false;
      }
    }
    if (sensor::Sensor *encoder = this->encoder_sensors_[motor]; encoder != nullptr) {
      if (this->read_bytes(REG_ENCODER + motor * 4, data, 4)) {
        encoder->publish_state(encode_value_le<int32_t>(data));
      } else {
        ok = false;
      }
    }
  }
  if (this->current_sensor_ != nullptr) {
    if (this->read_bytes(REG_MOTOR_CURRENT, data, 4)) {
      const uint32_t bits = encode_value_le<uint32_t>(data);
      float amperes;
      std::memcpy(&amperes, &bits, sizeof(amperes));
      this->current_sensor_->publish_state(amperes);
    } else {
      ok = false;
    }
  }
  if (this->voltage_sensor_ != nullptr) {
    if (this->read_bytes(REG_VIN_MILLIVOLTS, data, 2)) {
      this->voltage_sensor_->publish_state(encode_value_le<uint16_t>(data) / 1000.0f);
    } else {
      ok = false;
    }
  }
#endif
  this->status_comm_result(ok);
}

void M5StackUnit4EncoderMotor::dump_config() {
  ESP_LOGCONFIG(TAG,
                "M5Stack Unit 4EncoderMotor Driver:\n"
                "  Motor modes: %s, %s, %s, %s\n"
                "  Soft start mask: 0x%02X",
                LOG_STR_ARG(MotorModeStrings::get_log_str(static_cast<uint8_t>(this->motors_[0].mode))),
                LOG_STR_ARG(MotorModeStrings::get_log_str(static_cast<uint8_t>(this->motors_[1].mode))),
                LOG_STR_ARG(MotorModeStrings::get_log_str(static_cast<uint8_t>(this->motors_[2].mode))),
                LOG_STR_ARG(MotorModeStrings::get_log_str(static_cast<uint8_t>(this->motors_[3].mode))),
                this->soft_start_mask_);
  LOG_I2C_DEVICE(this);
  LOG_UPDATE_INTERVAL(this);
}

bool M5StackUnit4EncoderMotor::write_target(uint8_t motor, float value) {
  this->last_targets_[motor] = value;
  if (!this->accepts_writes_())
    return false;
  const MotorMode mode = this->motors_[motor].mode;
  const auto rounded = static_cast<int32_t>(lroundf(value));
  bool ok;
  if (mode == MotorMode::MOTOR_MODE_POSITION) {
    uint8_t data[4];
    put_le32(data, static_cast<uint32_t>(rounded));
    ok = this->write_bytes(config_reg(motor, CONFIG_POSITION_TARGET), data, sizeof(data));
  } else {
    const uint8_t reg =
        mode == MotorMode::MOTOR_MODE_SPEED ? config_reg(motor, CONFIG_SPEED_TARGET) : REG_PWM_DUTY + motor;
    ok = this->write_byte(reg, static_cast<uint8_t>(static_cast<int8_t>(rounded)));
  }
  if (!this->status_comm_result(ok))
    return false;
#ifdef USE_NUMBER
  // The value sent, which a fractional request was rounded to
  PUBLISH_STATE(this->target_numbers_[motor], static_cast<float>(rounded));
#endif
  return true;
}

bool M5StackUnit4EncoderMotor::write_rgb(uint8_t red, uint8_t green, uint8_t blue) {
  this->last_rgb_ = {red, green, blue};
  if (!this->accepts_writes_())
    return false;
  // Brightness 255 leaves the colour as sent; the light state already applied its own brightness
  const uint8_t data[5] = {blue, green, red, 0, 255};
  return this->status_comm_result(this->write_bytes(REG_RGB, data, sizeof(data)));
}

}  // namespace esphome::m5stack_unit_4encoder_motor
