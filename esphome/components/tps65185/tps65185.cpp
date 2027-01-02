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

// The datasheet minimum from WAKEUP high to I2C is 1.8 ms; millis() counts whole milliseconds
static constexpr uint32_t WAKEUP_DELAY_MS = 3;
static constexpr uint32_t POWER_UP_TIMEOUT_MS = 500;
static constexpr uint32_t CONVERSION_TIMEOUT_MS = 100;
// The default power-down sequence (3 + 6 + 24 + 48 ms)
static constexpr uint32_t POWER_DOWN_MS = 81;
// The power-down sequence and the 100 ms discharge delay, which end before the chip sleeps and resets its registers
static constexpr uint32_t SLEEP_ENTRY_MS = POWER_DOWN_MS + 100;

void TPS65185::setup() {
  setup_output_pin(this->pwrup_pin_, false);
  setup_output_pin(this->vcom_ctrl_pin_, false);
  setup_output_pin(this->wakeup_pin_, true);
  if (this->power_good_pin_ != nullptr)
    this->power_good_pin_->setup();
  delay(WAKEUP_DELAY_MS);
  const bool ok = this->read_byte(REG_REVID, &this->revision_);
  // After a restart that skipped the shutdown hooks the rails may still be on, so the wake waits for their discharge
  this->sleep_();
  // loop() disables itself when idle; a request made before setup() keeps it running
  this->setup_check(ok);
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

bool TPS65185::teardown() {
  if (this->is_failed() || !this->power_requested_)
    return true;
  this->tearing_down_ = true;
  // Teardown passes don't move the loop clock on, which loop() times the power sequence by
  LoopBlockingGuard clock{this, LOG_STR("teardown"), millis()};
  this->loop();
  return false;
}

void TPS65185::on_powerdown() {
  this->power_requested_ = false;
  this->power_down_();
  this->sleep_();
}

void TPS65185::request_power(bool on) {
  if (on)
    this->power_failed_ = false;
  this->power_requested_ = on;
  this->start_work_();
}

PowerState TPS65185::get_power_state() const {
  if (this->power_failed_ || (this->power_requested_ && this->is_failed()))
    return PowerState::POWER_STATE_FAILED;
  if (!this->power_requested_)
    return PowerState::POWER_STATE_OFF;
  if (this->state_ == ChipState::CHIP_STATE_ACTIVE)
    return PowerState::POWER_STATE_GOOD;
  return PowerState::POWER_STATE_STARTING;
}

void TPS65185::start_work_() {
  // A failed component never runs loop(), which would release the request
  if (this->is_failed())
    return;
  // The loop interval could otherwise hold back the first step
  this->high_freq_.start();
  this->enable_loop();
}

void TPS65185::loop() {
  const uint32_t now = App.get_loop_component_start_time();
  switch (this->state_) {
    case ChipState::CHIP_STATE_SLEEP:
      if (!this->power_requested_ && this->temperature_read_ == TemperatureRead::TEMPERATURE_READ_NONE)
        break;
      if (now - this->state_start_ < SLEEP_ENTRY_MS)
        break;
      this->wakeup_pin_->digital_write(true);
      // An I/O expander write can take a while, so the wait starts after it, not at the cached loop time
      this->state_start_ = millis();
      this->state_ = ChipState::CHIP_STATE_WAKING;
      break;

    case ChipState::CHIP_STATE_WAKING:
      if (millis() - this->state_start_ < WAKEUP_DELAY_MS)
        break;
      // Sleep resets the registers, so VCOM is written after every wake up
      if (!this->write_vcom_()) {
        if (this->power_requested_)
          this->power_failed_ = true;
        this->power_requested_ = false;
        this->sleep_();
        // A logger callback may request power again, so the warning comes after the state changes
        this->status_set_warning(LOG_STR("VCOM write failed"));
        this->fail_temperature_();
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

    case ChipState::CHIP_STATE_POWERING_DOWN:
      // A power-up started before the sequence ends would read power good from rails still going down
      if (this->power_requested_ && now - this->state_start_ < POWER_DOWN_MS)
        break;
      this->state_ = ChipState::CHIP_STATE_STANDBY;
      break;

    case ChipState::CHIP_STATE_POWERING_UP:
    case ChipState::CHIP_STATE_CHECKING:
      if (!this->power_requested_) {
        this->power_down_();
        break;
      }
      if (this->power_good_()) {
        if (this->state_ == ChipState::CHIP_STATE_CHECKING) {
          ESP_LOGV(TAG, "Rails up in %" PRIu32 " ms", now - this->state_start_);
          this->status_clear_warning();
          this->state_ = ChipState::CHIP_STATE_ACTIVE;
          break;
        }
        // Also turns on the 3.3 V switch, which the power-up sequence leaves off. A failed write is tried again
        // until the power-up timeout.
        if (this->write_byte(REG_ENABLE, ENABLE_ALL_RAILS)) {
          this->state_ = ChipState::CHIP_STATE_CHECKING;
          break;
        }
      }
      if (now - this->state_start_ >= POWER_UP_TIMEOUT_MS)
        this->power_fault_();
      break;

    case ChipState::CHIP_STATE_ACTIVE:
      // A reading in progress continues after the power down; power off does not wait for it
      if (this->power_requested_ && this->handle_temperature_(now))
        break;
      // A sensor callback run by handle_temperature_() may have asked to turn the power off
      if (!this->power_requested_)
        this->power_down_();
      break;
  }
  const bool idle = this->temperature_read_ == TemperatureRead::TEMPERATURE_READ_NONE &&
                    ((this->state_ == ChipState::CHIP_STATE_SLEEP && !this->power_requested_) ||
                     (this->state_ == ChipState::CHIP_STATE_ACTIVE && this->power_requested_));
  this->high_freq_.set(!idle);
  if (idle)
    this->disable_loop();
}

bool TPS65185::power_good_() {
  uint8_t mask = PG_ALL_RAILS;
  if (this->state_ == ChipState::CHIP_STATE_POWERING_UP) {
    // An expander's cached input is not refreshed during teardown, as its loop() no longer runs
    if (this->power_good_pin_ != nullptr && !this->tearing_down_)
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
  this->state_start_ = App.get_loop_component_start_time();
  this->state_ = ChipState::CHIP_STATE_POWERING_DOWN;
}

void TPS65185::power_fault_() {
  uint8_t pg;
  uint8_t int1;
  uint8_t int2;
  const bool read =
      this->read_byte(REG_PG, &pg) && this->read_byte(REG_INT1, &int1) && this->read_byte(REG_INT2, &int2);
  this->power_requested_ = false;
  this->power_failed_ = true;
  this->power_down_();
  // Sleep resets the fault bits even when reading INT1 and INT2 failed, so the next power up starts clean
  this->sleep_();
  // Logged after the state changes, as a logger callback may request power again
  if (read) {
    ESP_LOGW(TAG, "Power up timed out: PG 0x%02X, INT1 0x%02X, INT2 0x%02X", pg, int1, int2);
  } else {
    ESP_LOGW(TAG, "Power up timed out; status registers unreadable");
  }
  this->status_set_warning(LOG_STR("Power up failed"));
}

void TPS65185::sleep_() {
  // The chip finishes discharging the rails before it sleeps
  this->wakeup_pin_->digital_write(false);
  this->state_start_ = App.get_loop_component_start_time();
  this->state_ = ChipState::CHIP_STATE_SLEEP;
}

#ifdef USE_TPS65185_TEMPERATURE
void TPS65185::request_temperature() {
  // The define is set for every hub when any of them has a sensor
  if (this->temperature_sensor_ == nullptr)
    return;
  if (this->is_failed()) {
    // Marking a reading as pending makes a retry from a state callback return here without recursing
    if (this->temperature_read_ != TemperatureRead::TEMPERATURE_READ_NONE)
      return;
    this->temperature_read_ = TemperatureRead::TEMPERATURE_READ_REQUESTED;
    this->temperature_sensor_->publish_state(NAN);
    this->temperature_read_ = TemperatureRead::TEMPERATURE_READ_NONE;
    return;
  }
  if (this->temperature_read_ == TemperatureRead::TEMPERATURE_READ_NONE)
    this->temperature_read_ = TemperatureRead::TEMPERATURE_READ_REQUESTED;
  this->start_work_();
}

void TPS65185TemperatureSensor::dump_config() { LOG_SENSOR("", "TPS65185 Temperature", this); }
#endif

void TPS65185::fail_temperature_() {
#ifdef USE_TPS65185_TEMPERATURE
  if (this->temperature_read_ == TemperatureRead::TEMPERATURE_READ_NONE)
    return;
  // Reset first, so a callback run by publish_state() can request a new reading
  this->temperature_read_ = TemperatureRead::TEMPERATURE_READ_NONE;
  this->status_set_warning(LOG_STR("Temperature read failed"));
  this->temperature_sensor_->publish_state(NAN);
#endif
}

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
      if (!this->power_failed_)
        this->status_clear_warning();
      this->temperature_sensor_->publish_state(static_cast<int8_t>(value));
      return false;
    }
  }
  this->fail_temperature_();
#endif
  return false;
}

}  // namespace esphome::tps65185
