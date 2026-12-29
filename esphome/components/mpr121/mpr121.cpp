#include "mpr121.h"

#include <cstdint>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::mpr121 {

ESPHOME_LOG_TAG(TAG, "mpr121");

void MPR121Component::setup() {
  this->disable_loop();
  // soft reset device
  this->write_byte(MPR121_SOFTRESET, 0x63);
  this->set_timeout(100, [this]() {
    if (!this->setup_check(this->write_byte(MPR121_ECR, 0x0)))
      return;
#ifdef USE_MPR121_CHANNEL_PUBLISHERS
    if (this->thresholds_publisher_ != nullptr)
      this->thresholds_publisher_();
#endif
    this->write_byte(MPR121_MHDR, 0x01);
    this->write_byte(MPR121_NHDR, 0x01);
    this->write_byte(MPR121_NCLR, 0x0E);
    this->write_byte(MPR121_FDLR, 0x00);

    this->write_byte(MPR121_MHDF, 0x01);
    this->write_byte(MPR121_NHDF, 0x05);
    this->write_byte(MPR121_NCLF, 0x01);
    this->write_byte(MPR121_FDLF, 0x00);

    this->write_byte(MPR121_NHDT, 0x00);
    this->write_byte(MPR121_NCLT, 0x00);
    this->write_byte(MPR121_FDLT, 0x00);

    this->write_byte(MPR121_DEBOUNCE, this->debounce_);
    // default, 16uA charge current
    this->write_byte(MPR121_CONFIG1, 0x10);
    // 0.5uS encoding, 1ms period
    this->write_byte(MPR121_CONFIG2, 0x20);

    // Write the Electrode Configuration Register
    // * Highest 2 bits is "Calibration Lock", which we set to a value corresponding to 5 bits.
    // * The 2 bits below is "Proximity Enable" and are left at 0.
    // * The 4 least significant bits control how many electrodes are enabled. Electrodes are enabled
    //   as a range, starting at 0 up to the highest channel index used.
    this->write_byte(MPR121_ECR, 0x80 | (this->max_touch_channel_ + 1));

    this->flush_gpio_();
    this->enable_loop();
  });
}

// Debounce register 0x5B: DR (release) in bits 6:4, DT (touch) in bits 2:0
void MPR121Component::set_touch_debounce(uint8_t debounce) {
  this->debounce_ = (this->debounce_ & 0x70) | (debounce & 0x07);
}

void MPR121Component::set_release_debounce(uint8_t debounce) {
  this->debounce_ = (this->debounce_ & 0x07) | ((debounce & 0x07) << 4);
}

#ifdef USE_MPR121_CHANNEL_PUBLISHERS
void MPR121Component::write_thresholds(uint8_t channel, uint8_t touch, uint8_t release) {
  this->write_byte(MPR121_TOUCHTH_0 + 2 * channel, touch);
  this->write_byte(MPR121_RELEASETH_0 + 2 * channel, release);
}
#endif

void MPR121Component::dump_config() {
  ESP_LOGCONFIG(TAG, "MPR121:");
  LOG_I2C_DEVICE(this);
}
void MPR121Component::loop() {
#ifdef USE_MPR121_CHANNEL_PUBLISHERS
  if (this->channels_publisher_ != nullptr) {
    uint16_t val = 0;
    this->read_byte_16_le(MPR121_TOUCHSTATUS_L, &val);
    this->channels_publisher_(val);
  }
#endif

  this->read_byte(MPR121_GPIODATA, &this->gpio_input_);
}

bool MPR121Component::digital_read(uint8_t pin) { return (this->gpio_input_ & (1 << (pin - 4))) != 0; }

void MPR121Component::digital_write(uint8_t pin, bool value) {
  const uint8_t ionum = pin - 4;
  assign_bits(this->gpio_output_, 1 << ionum, value);
  this->flush_gpio_();
}

void MPR121Component::pin_mode(uint8_t pin, gpio::Flags flags) {
  const uint8_t ionum = pin - 4;
  this->gpio_enable_ |= (1 << ionum);
  if (flags & gpio::FLAG_INPUT) {
    this->gpio_direction_ &= ~(1 << ionum);
  } else if (flags & gpio::FLAG_OUTPUT) {
    this->gpio_direction_ |= 1 << ionum;
  }
  this->flush_gpio_();
}

bool MPR121Component::flush_gpio_() {
  if (this->is_failed()) {
    return false;
  }

  // TODO: The CTL registers can configure internal pullup/pulldown resistors.
  this->write_byte(MPR121_GPIOCTL0, 0x00);
  this->write_byte(MPR121_GPIOCTL1, 0x00);
  this->write_byte(MPR121_GPIOEN, this->gpio_enable_);
  this->write_byte(MPR121_GPIODIR, this->gpio_direction_);

  return this->status_comm_result(this->write_byte(MPR121_GPIODATA, this->gpio_output_));
}

}  // namespace esphome::mpr121

ESPHOME_EXPANDER_PIN_SUMMARY(esphome::mpr121::MPR121Component, "ELE%u on MPR121")
