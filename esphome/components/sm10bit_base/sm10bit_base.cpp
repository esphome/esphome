#include "sm10bit_base.h"
#include "esphome/core/helpers.h"

namespace esphome::sm10bit_base {

static constexpr uint8_t SM10BIT_MODEL_ID = 0xC0;

static constexpr uint8_t SM10BIT_ADDR_STANDBY = 0x0;
static constexpr uint8_t SM10BIT_ADDR_START_3CH = 0x8;
static constexpr uint8_t SM10BIT_ADDR_START_2CH = 0x10;
static constexpr uint8_t SM10BIT_ADDR_START_5CH = 0x18;

static constexpr uint8_t SM10BIT_DELAY = 2;

// Some SM2335/SM2235 boards (observed on a BK7238 running LibreTiny) accept
// only a single frame session after boot and then ignore all bus traffic.
// Two LibreTiny-only changes fix this on the tested board: the ack bit keeps
// the data pin a driven-low output instead of flipping its pin mode to input
// and back mid-frame, and the frame sequence repeats over successive loop()
// calls, which masks the sessions the chip still drops. Other platforms keep
// today's behavior unchanged.
#ifdef USE_LIBRETINY
static constexpr uint8_t SM10BIT_REPEATS = 3;
#endif

// Power current values
// HEX | Binary | RGB level | White level | Config value
// 0x0 | 0000   | RGB 10mA  | CW 5mA      | 0
// 0x1 | 0001   | RGB 20mA  | CW 10mA     | 1
// 0x2 | 0010   | RGB 30mA  | CW 15mA     | 2 - Default spec color value
// 0x3 | 0011   | RGB 40mA  | CW 20mA     | 3
// 0x4 | 0100   | RGB 50mA  | CW 25mA     | 4 - Default spec white value
// 0x5 | 0101   | RGB 60mA  | CW 30mA     | 5
// 0x6 | 0110   | RGB 70mA  | CW 35mA     | 6
// 0x7 | 0111   | RGB 80mA  | CW 40mA     | 7
// 0x8 | 1000   | RGB 90mA  | CW 45mA     | 8
// 0x9 | 1001   | RGB 100mA | CW 50mA     | 9
// 0xA | 1010   | RGB 110mA | CW 55mA     | 10
// 0xB | 1011   | RGB 120mA | CW 60mA     | 11
// 0xC | 1100   | RGB 130mA | CW 65mA     | 12
// 0xD | 1101   | RGB 140mA | CW 70mA     | 13
// 0xE | 1110   | RGB 150mA | CW 75mA     | 14
// 0xF | 1111   | RGB 160mA | CW 80mA     | 15

static bool channels_off(const std::array<uint16_t, 5> &amounts) {
  for (uint16_t amount : amounts) {
    if (amount != 0) {
      return false;
    }
  }
  return true;
}

static void fill_data_frame(const std::array<uint16_t, 5> &amounts, uint8_t max_color, uint8_t max_white,
                            uint8_t *data) {
  const bool color_on = amounts[0] > 0 || amounts[1] > 0 || amounts[2] > 0;
  const bool white_on = amounts[3] > 0 || amounts[4] > 0;
  uint8_t addr = SM10BIT_ADDR_START_5CH;
  if (color_on && !white_on) {
    addr = SM10BIT_ADDR_START_3CH;
  } else if (white_on && !color_on) {
    addr = SM10BIT_ADDR_START_2CH;
  }

  data[0] = SM10BIT_MODEL_ID + addr;
  // Only the max power of the channel groups being driven is sent
  data[1] = (color_on ? max_color << 4 : 0) | (white_on ? max_white : 0);
  for (size_t i = 0; i < amounts.size(); i++) {
    put_be16(data + 2 + i * 2, amounts[i]);
  }
}

void Sm10BitBase::setup() {
  setup_output_pin(this->data_pin_, true);
  setup_output_pin(this->clock_pin_, true);
}

void Sm10BitBase::loop() {
#ifdef USE_LIBRETINY
  // One frame per loop() call: the main-loop cadence spaces the repeated
  // frames without blocking anything.
  if (this->session_len_ == 0) {
    this->session_len_ = SM10BIT_REPEATS * (channels_off(this->pwm_amounts_) ? 2 : 1);
  } else if (this->session_pos_ >= this->session_len_) {
    // Session complete; go idle until write_channel() changes a value.
    this->disable_loop();
    this->session_pos_ = 0;
    this->session_len_ = 0;
    return;
  }

  uint8_t data[12]{};
  if (channels_off(this->pwm_amounts_) && this->session_pos_ % 2 == 1) {
    // Every second frame of an all-off session puts the chip to sleep.
    data[0] = SM10BIT_MODEL_ID + SM10BIT_ADDR_STANDBY;
  } else {
    fill_data_frame(this->pwm_amounts_, this->max_power_color_channels_, this->max_power_white_channels_, data);
  }
  this->write_buffer_(data, sizeof(data));
  this->session_pos_++;
#else
  this->disable_loop();

  uint8_t data[12]{};
  fill_data_frame(this->pwm_amounts_, this->max_power_color_channels_, this->max_power_white_channels_, data);
  this->write_buffer_(data, sizeof(data));

  if (channels_off(this->pwm_amounts_)) {
    // All channels are off, so put the chip to sleep
    data[0] = SM10BIT_MODEL_ID + SM10BIT_ADDR_STANDBY;
    this->write_buffer_(data, sizeof(data));
  }
#endif
}

void Sm10BitBase::write_channel(uint8_t channel, float state) {
  auto value = static_cast<uint16_t>(state * 0x3FF);
  if (this->pwm_amounts_[channel] != value) {
    this->pwm_amounts_[channel] = value;
#ifdef USE_LIBRETINY
    // Restart the session so the new values get a full set of repeats.
    this->session_pos_ = 0;
    this->session_len_ = 0;
#endif
    this->enable_loop();
  }
}

void Sm10BitBase::write_bit_(bool value) {
  this->data_pin_->digital_write(value);
  delayMicroseconds(SM10BIT_DELAY);
  pulse_pin(this->clock_pin_, true, SM10BIT_DELAY);
  delayMicroseconds(SM10BIT_DELAY);
}

void Sm10BitBase::write_byte_(uint8_t data) {
  for (uint8_t mask = 0x80; mask; mask >>= 1) {
    this->write_bit_(data & mask);
  }

  // ack bit
#ifdef USE_LIBRETINY
  // The chip does not drive data, so keep the pin as an output held low and
  // only provide the ninth clock pulse. Flipping the pin mode to input and
  // back is a timing hazard on LibreTiny and gains nothing.
  this->data_pin_->digital_write(false);
  pulse_pin(this->clock_pin_, true, SM10BIT_DELAY);
  delayMicroseconds(SM10BIT_DELAY);
#else
  this->data_pin_->pin_mode(gpio::FLAG_INPUT);
  pulse_pin(this->clock_pin_, true, SM10BIT_DELAY);
  delayMicroseconds(SM10BIT_DELAY);
  this->data_pin_->pin_mode(gpio::FLAG_OUTPUT);
#endif
}

void Sm10BitBase::write_buffer_(const uint8_t *buffer, uint8_t size) {
  this->data_pin_->digital_write(false);
  delayMicroseconds(SM10BIT_DELAY);
  this->clock_pin_->digital_write(false);
  delayMicroseconds(SM10BIT_DELAY);

  for (uint32_t i = 0; i < size; i++) {
    this->write_byte_(buffer[i]);
  }

  this->clock_pin_->digital_write(true);
  delayMicroseconds(SM10BIT_DELAY);
  this->data_pin_->digital_write(true);
  delayMicroseconds(SM10BIT_DELAY);
}

}  // namespace esphome::sm10bit_base
