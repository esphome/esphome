#include "tps65185.h"

#include "esphome/core/application.h"
#include "esphome/core/gpio_pin.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::tps65185 {

ESPHOME_LOG_TAG(TAG, "tps65185");

static constexpr uint8_t REG_TMST_VALUE = 0x00;
static constexpr uint8_t REG_ENABLE = 0x01;
static constexpr uint8_t REG_VCOM1 = 0x03;
static constexpr uint8_t REG_VCOM2 = 0x04;
static constexpr uint8_t REG_INT1 = 0x07;
static constexpr uint8_t REG_INT2 = 0x08;
static constexpr uint8_t REG_TMST1 = 0x0D;
static constexpr uint8_t REG_PG = 0x0F;
static constexpr uint8_t REG_REVID = 0x10;

// V3P3_EN, VCOM_EN, VDDH_EN, VPOS_EN, VEE_EN and VNEG_EN
static constexpr uint8_t ENABLE_ALL_RAILS = 0x3F;
// The PWR_GOOD pin covers VDDH, VPOS, VEE and VNEG
static constexpr uint8_t PG_PIN_RAILS = 0x5A;
// PWR_GOOD rails plus the two boost converters
static constexpr uint8_t PG_ALL_RAILS = 0xFA;
// VCOM2 bit 2 is unused and resets to 1
static constexpr uint8_t VCOM2_RESET_BITS = 0x04;
static constexpr uint8_t TMST1_READ_THERM = 0x80;
static constexpr uint8_t TMST1_CONV_END = 0x20;

// The datasheet minimum from WAKEUP high to I2C is 1.8 ms
static constexpr uint32_t WAKEUP_DELAY_MS = 2;
// Loop times are cached whole milliseconds, so the wait in loop() needs a margin over WAKEUP_DELAY_MS
static constexpr uint32_t WAKEUP_LOOP_WAIT_MS = 4;
static constexpr uint32_t POWER_UP_TIMEOUT_MS = 500;
static constexpr uint32_t CONVERSION_TIMEOUT_MS = 100;

void TPS65185::setup() {
  setup_output_pin(this->pwrup_pin_, false);
  setup_output_pin(this->vcom_ctrl_pin_, false);
  setup_output_pin(this->wakeup_pin_, true);
  if (this->power_good_pin_ != nullptr)
    this->power_good_pin_->setup();
  delay(WAKEUP_DELAY_MS);
  const bool ok = this->read_byte(REG_REVID, &this->revision_);
  this->wakeup_pin_->digital_write(false);
  if (!this->setup_check(ok))
    return;
  this->disable_loop();
}

void TPS65185::dump_config() {
  ESP_LOGCONFIG(TAG,
                "TPS65185:\n"
                "  Revision: 0x%02X\n"
                "  VCOM: -%u.%02u V",
                this->revision_, this->vcom_ / 100, this->vcom_ % 100);
  LOG_I2C_DEVICE(this);
  LOG_PIN("  WAKEUP Pin: ", this->wakeup_pin_);
  LOG_PIN("  PWRUP Pin: ", this->pwrup_pin_);
  LOG_PIN("  VCOM_CTRL Pin: ", this->vcom_ctrl_pin_);
  LOG_PIN("  PWR_GOOD Pin: ", this->power_good_pin_);
}

void TPS65185::request_power(bool on) {
  if (on)
    this->power_failed_ = false;
  this->power_requested_ = on;
  this->enable_loop();
}

PowerState TPS65185::get_power_state() const {
  if (this->power_failed_)
    return PowerState::POWER_STATE_FAILED;
  if (this->state_ == ChipState::CHIP_STATE_ACTIVE)
    return PowerState::POWER_STATE_GOOD;
  if (this->power_requested_)
    return PowerState::POWER_STATE_STARTING;
  return PowerState::POWER_STATE_OFF;
}

void TPS65185::loop() {
  const uint32_t now = App.get_loop_component_start_time();
  switch (this->state_) {
    case ChipState::CHIP_STATE_SLEEP:
      if (!this->power_requested_ && this->temperature_read_ == TemperatureRead::TEMPERATURE_READ_NONE) {
        this->disable_loop();
        break;
      }
      this->wakeup_pin_->digital_write(true);
      this->state_start_ = now;
      this->state_ = ChipState::CHIP_STATE_WAKING;
      break;

    case ChipState::CHIP_STATE_WAKING:
      if (now - this->state_start_ < WAKEUP_LOOP_WAIT_MS)
        break;
      // Sleep resets the registers, so VCOM is written after every wake up
      if (!this->write_vcom_()) {
        ESP_LOGW(TAG, "VCOM write failed");
        this->status_set_warning();
        this->power_failed_ = this->power_requested_;
        this->power_requested_ = false;
        this->temperature_read_ = TemperatureRead::TEMPERATURE_READ_NONE;
        this->sleep_();
        break;
      }
      this->state_ = ChipState::CHIP_STATE_STANDBY;
      break;

    case ChipState::CHIP_STATE_STANDBY:
      if (this->handle_temperature_(now))
        break;
      if (!this->power_requested_) {
        this->sleep_();
        break;
      }
      this->pwrup_pin_->digital_write(true);
      this->vcom_ctrl_pin_->digital_write(true);
      this->state_start_ = now;
      this->state_ = ChipState::CHIP_STATE_POWERING_UP;
      break;

    case ChipState::CHIP_STATE_POWERING_UP:
    case ChipState::CHIP_STATE_CHECKING:
      if (!this->power_requested_) {
        this->power_down_();
        break;
      }
      if (this->power_good_()) {
        if (this->state_ == ChipState::CHIP_STATE_POWERING_UP) {
          // Also turns on the 3.3 V switch, which the power-up sequence leaves off
          this->write_byte(REG_ENABLE, ENABLE_ALL_RAILS);
          this->state_ = ChipState::CHIP_STATE_CHECKING;
        } else {
          ESP_LOGV(TAG, "Rails up in %" PRIu32 " ms", now - this->state_start_);
          this->status_clear_warning();
          this->state_ = ChipState::CHIP_STATE_ACTIVE;
        }
        break;
      }
      if (now - this->state_start_ >= POWER_UP_TIMEOUT_MS)
        this->power_fault_();
      break;

    case ChipState::CHIP_STATE_ACTIVE:
      if (!this->power_requested_) {
        this->power_down_();
        break;
      }
      if (!this->handle_temperature_(now))
        this->disable_loop();
      break;
  }
  this->high_freq_.set(this->state_ == ChipState::CHIP_STATE_WAKING ||
                       this->state_ == ChipState::CHIP_STATE_POWERING_UP ||
                       this->state_ == ChipState::CHIP_STATE_CHECKING ||
                       this->temperature_read_ == TemperatureRead::TEMPERATURE_READ_CONVERTING);
}

bool TPS65185::power_good_() {
  uint8_t mask = PG_ALL_RAILS;
  if (this->state_ == ChipState::CHIP_STATE_POWERING_UP) {
    if (this->power_good_pin_ != nullptr)
      return this->power_good_pin_->digital_read();
    mask = PG_PIN_RAILS;
  }
  uint8_t pg;
  return this->read_byte(REG_PG, &pg) && (pg & mask) == mask;
}

bool TPS65185::write_vcom_() {
  return this->write_byte(REG_VCOM1, this->vcom_ & 0xFF) &&
         this->write_byte(REG_VCOM2, VCOM2_RESET_BITS | (this->vcom_ >> 8));
}

void TPS65185::power_down_() {
  this->vcom_ctrl_pin_->digital_write(false);
  this->pwrup_pin_->digital_write(false);
  this->state_ = ChipState::CHIP_STATE_STANDBY;
}

void TPS65185::power_fault_() {
  // Reading INT1 and INT2 clears the fault bits, which the chip needs before the rails can come up again
  uint8_t pg = 0;
  uint8_t int1 = 0;
  uint8_t int2 = 0;
  this->read_byte(REG_PG, &pg);
  this->read_byte(REG_INT1, &int1);
  this->read_byte(REG_INT2, &int2);
  ESP_LOGW(TAG, "Power up timed out: PG 0x%02X, INT1 0x%02X, INT2 0x%02X", pg, int1, int2);
  this->status_set_warning(LOG_STR("Power up failed"));
  this->power_requested_ = false;
  this->power_failed_ = true;
  this->power_down_();
}

void TPS65185::sleep_() {
  // The chip finishes discharging the rails before it sleeps
  this->wakeup_pin_->digital_write(false);
  this->state_ = ChipState::CHIP_STATE_SLEEP;
}

#ifdef USE_TPS65185_TEMPERATURE
void TPS65185::request_temperature() {
  if (this->temperature_read_ == TemperatureRead::TEMPERATURE_READ_NONE)
    this->temperature_read_ = TemperatureRead::TEMPERATURE_READ_REQUESTED;
  this->enable_loop();
}

void TPS65185TemperatureSensor::dump_config() { LOG_SENSOR("", "TPS65185 Temperature", this); }
#endif

bool TPS65185::handle_temperature_(uint32_t now) {
#ifdef USE_TPS65185_TEMPERATURE
  switch (this->temperature_read_) {
    case TemperatureRead::TEMPERATURE_READ_NONE:
      return false;

    case TemperatureRead::TEMPERATURE_READ_REQUESTED:
      if (!this->write_byte(REG_TMST1, TMST1_READ_THERM))
        break;
      this->state_start_ = now;
      this->temperature_read_ = TemperatureRead::TEMPERATURE_READ_CONVERTING;
      return true;

    case TemperatureRead::TEMPERATURE_READ_CONVERTING: {
      uint8_t tmst1;
      if (!this->read_byte(REG_TMST1, &tmst1))
        break;
      if ((tmst1 & TMST1_CONV_END) == 0) {
        if (now - this->state_start_ < CONVERSION_TIMEOUT_MS)
          return true;
        break;
      }
      uint8_t value;
      if (!this->read_byte(REG_TMST_VALUE, &value))
        break;
      this->temperature_read_ = TemperatureRead::TEMPERATURE_READ_NONE;
      this->temperature_sensor_->publish_state(static_cast<int8_t>(value));
      return false;
    }
  }
  ESP_LOGW(TAG, "Temperature read failed");
  this->temperature_read_ = TemperatureRead::TEMPERATURE_READ_NONE;
  this->temperature_sensor_->publish_state(NAN);
#endif
  return false;
}

}  // namespace esphome::tps65185
