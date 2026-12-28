#include "gt911_touchscreen.h"

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/gpio.h"

namespace esphome::gt911 {

ESPHOME_LOG_TAG(TAG, "gt911.touchscreen");

static const uint8_t PRIMARY_ADDRESS = 0x5D;    // default I2C address for GT911
static const uint8_t SECONDARY_ADDRESS = 0x14;  // secondary I2C address for GT911
static const uint8_t GET_TOUCH_STATE[2] = {0x81, 0x4E};
static const uint8_t CLEAR_TOUCH_STATE[3] = {0x81, 0x4E, 0x00};
static const uint8_t GET_TOUCHES[2] = {0x81, 0x4F};
static const uint8_t GET_SWITCHES[2] = {0x80, 0x4D};
static const uint8_t GET_CONFIG[2] = {0x80, 0x47};
static const size_t MAX_TOUCHES = 5;  // max number of possible touches reported
static const size_t MAX_BUTTONS = 4;  // max number of buttons scanned

#define ERROR_CHECK(err) \
  if (!this->status_comm_check((err) == i2c::ERROR_OK)) \
    return;

// Reset sequence (Goodix GT911 datasheet): INT held low while RST is released selects address 0x5D, then
// T3 + T4 pass before INT is handed back to the chip as its interrupt output, and the chip needs 50 ms more
// before it is addressed (GT911 Programming Guide 4.3)
static constexpr uint32_t RESET_LOW_MS = 200;
static constexpr uint32_t RESET_SETTLE_MS = 300;
static constexpr uint32_t INTERRUPT_RELEASE_WAIT_MS = 50;
static constexpr uint32_t RETRY_WAIT_MS = RESET_LOW_MS + RESET_SETTLE_MS + INTERRUPT_RELEASE_WAIT_MS;
static constexpr uint8_t MAX_SETUP_ATTEMPTS = 3;

void GT911Touchscreen::setup() {
#ifdef GT911_BUTTON_COUNT
  for (auto &button : this->buttons_)
    button.sensor->publish_initial_state(false);
#endif
  if (this->reset_pin_ != nullptr) {
    setup_output_pin(this->reset_pin_, false);
    if (this->interrupt_pin_ != nullptr)
      this->interrupt_pin_->setup();
    this->start_reset_();
    return;
  }
  // Expander pins must leave output mode too, or the chip cannot drive its interrupt line
  if (this->interrupt_pin_ != nullptr)
    this->interrupt_pin_->pin_mode(gpio::FLAG_INPUT);
  this->setup_internal_();
}

void GT911Touchscreen::start_reset_() {
  this->reset_pin_->digital_write(false);
  if (this->interrupt_pin_ != nullptr) {
    this->interrupt_pin_->pin_mode(gpio::FLAG_OUTPUT);
    this->interrupt_pin_->digital_write(false);
  }
  this->set_timeout(RESET_LOW_MS, [this] {
    this->reset_pin_->digital_write(true);
    this->set_timeout(RESET_SETTLE_MS, [this] {
      if (this->interrupt_pin_ != nullptr)
        this->interrupt_pin_->pin_mode(gpio::FLAG_INPUT);
      this->set_timeout(INTERRUPT_RELEASE_WAIT_MS, [this] { this->setup_internal_(); });
    });
  });
}

void GT911Touchscreen::setup_internal_() {
  uint8_t data[5]{};
  i2c::ErrorCode err = this->write(GET_CONFIG, sizeof(GET_CONFIG));
  if (err != i2c::ERROR_OK) {
    this->address_ = this->address_ == PRIMARY_ADDRESS ? SECONDARY_ADDRESS : PRIMARY_ADDRESS;
    err = this->write(GET_CONFIG, sizeof(GET_CONFIG));
  }
  if (err == i2c::ERROR_OK)
    err = this->read(data, sizeof(data));
  const uint16_t x_res = encode_value_le<uint16_t>(&data[1]);
  const uint16_t y_res = encode_value_le<uint16_t>(&data[3]);

  if (err != i2c::ERROR_OK || x_res == 0 || y_res == 0) {
    if (++this->attempt_ < MAX_SETUP_ATTEMPTS) {
      if (err != i2c::ERROR_OK) {
        ESP_LOGW(TAG, "No response, retrying (%u/%u)", this->attempt_ + 1, MAX_SETUP_ATTEMPTS);
      } else {
        ESP_LOGW(TAG, "Empty configuration at 0x%02X, retrying (%u/%u)", this->address_, this->attempt_ + 1,
                 MAX_SETUP_ATTEMPTS);
      }
      if (this->reset_pin_ != nullptr) {
        this->start_reset_();
      } else {
        this->set_timeout(RETRY_WAIT_MS, [this] { this->setup_internal_(); });
      }
      return;
    }
    if (!this->setup_check(err == i2c::ERROR_OK))
      return;
    ESP_LOGW(TAG, "Empty configuration at 0x%02X, touch may not work", this->address_);
  }
  ESP_LOGV(TAG, "Config version: 0x%02X, resolution: %ux%u", data[0], x_res, y_res);

  err = this->write(GET_SWITCHES, sizeof(GET_SWITCHES));
  if (err == i2c::ERROR_OK)
    err = this->read(data, 1);
  if (!this->setup_check(err == i2c::ERROR_OK))
    return;
  ESP_LOGD(TAG, "Switches ADDR: 0x%02X DATA: 0x%02X", this->address_, data[0]);

  // data[0] & 1 == 1  =>  controller uses falling edge  =>  active-low
  // data[0] & 1 == 0  =>  controller uses rising  edge  =>  active-high
  bool active_high = !(data[0] & 1);

  if (this->interrupt_pin_ != nullptr) {
    if (this->interrupt_pin_->is_internal()) {
      // Direct MCU pin: attach a hardware interrupt, no polling needed.
      this->attach_interrupt_(static_cast<InternalGPIOPin *>(this->interrupt_pin_),
                              active_high ? gpio::INTERRUPT_RISING_EDGE : gpio::INTERRUPT_FALLING_EDGE);
      ESP_LOGD(TAG, "Interrupt pin: hardware interrupt, active %s",
               active_high ? LOG_STR_LITERAL("HIGH") : LOG_STR_LITERAL("LOW"));
    } else {
      // IO expander pin: no hardware interrupt, the touch state is polled.
      ESP_LOGD(TAG, "Interrupt pin: IO expander polling mode, active %s",
               active_high ? LOG_STR_LITERAL("HIGH") : LOG_STR_LITERAL("LOW"));
    }
  }

  if (this->x_raw_max_ == 0 || this->y_raw_max_ == 0) {
    this->x_raw_max_ = x_res;
    this->y_raw_max_ = y_res;
    if (this->swap_x_y_)
      std::swap(this->x_raw_max_, this->y_raw_max_);
  }
  this->setup_done_ = true;
}

void GT911Touchscreen::update_touches() {
  this->skip_update_ = true;  // skip send touch events by default, set to false after successful error checks
  if (!this->setup_done_) {
    return;
  }

  i2c::ErrorCode err;
  uint8_t touch_state = 0;
  uint8_t data[MAX_TOUCHES + 1][8];  // 8 bytes each for each point, plus extra space for the key byte

  err = this->write(GET_TOUCH_STATE, sizeof(GET_TOUCH_STATE));
  ERROR_CHECK(err);
  err = this->read(&touch_state, 1);
  ERROR_CHECK(err);
  this->write(CLEAR_TOUCH_STATE, sizeof(CLEAR_TOUCH_STATE));
  uint8_t num_of_touches = touch_state & 0x07;

  if ((touch_state & 0x80) == 0 || num_of_touches > MAX_TOUCHES) {
    return;
  }

  err = this->write(GET_TOUCHES, sizeof(GET_TOUCHES));
  ERROR_CHECK(err);
  // num_of_touches is guaranteed to be 0..5. Also read the key data
  err = this->read(data[0], sizeof(data[0]) * num_of_touches + 1);
  ERROR_CHECK(err);

  this->skip_update_ = false;  // All error checks passed, send touch events
  for (uint8_t i = 0; i != num_of_touches; i++) {
    uint16_t id = data[i][0];
    uint16_t x = encode_uint16(data[i][2], data[i][1]);
    uint16_t y = encode_uint16(data[i][4], data[i][3]);
    this->add_raw_touch_position_(id, x, y);
  }
#ifdef GT911_BUTTON_COUNT
  auto keys = data[num_of_touches][0] & ((1 << MAX_BUTTONS) - 1);
  if (keys != this->button_state_) {
    this->button_state_ = keys;
    for (auto &button : this->buttons_)
      button.sensor->publish_state((keys & (1 << button.index)) != 0);
  }
#endif
}

void GT911Touchscreen::dump_config() {
  ESP_LOGCONFIG(TAG, "GT911 Touchscreen:");
  LOG_I2C_DEVICE(this);
  LOG_PIN("  Interrupt Pin: ", this->interrupt_pin_);
  LOG_PIN("  Reset Pin: ", this->reset_pin_);
#ifdef GT911_BUTTON_COUNT
  for (auto &button : this->buttons_) {
    LOG_BINARY_SENSOR("  ", "Button", button.sensor);
    ESP_LOGCONFIG(TAG, "    Index: %u", button.index);
  }
#endif
}

}  // namespace esphome::gt911
