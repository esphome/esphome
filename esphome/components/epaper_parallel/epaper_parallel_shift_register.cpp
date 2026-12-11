#include "epaper_parallel_shift_register.h"

#ifdef USE_ESP32_VARIANT_ESP32S3

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <driver/gpio.h>
#include <esp_rom_gpio.h>
#include <hal/lcd_periph.h>
#include <soc/gpio_sig_map.h>

namespace esphome::epaper_parallel {

ESPHOME_LOG_TAG(TAG, "epaper_parallel");

// Between updates, as the LilyGo driver leaves it: the supply on, STV low
static constexpr uint8_t IDLE_VALUE = CONFIG_POWER_ENABLE | CONFIG_POWER_DISABLE;
// During frames, which is what request_power_(true) and set_panel_outputs_(true) leave
static constexpr uint8_t RUN_VALUE =
    CONFIG_POWER_ENABLE | CONFIG_NEG_POWER | CONFIG_POS_POWER | CONFIG_STV | CONFIG_MODE | CONFIG_OE;

void EPaperParallelShiftRegister::setup_control_() {
  // The register comes up in an unknown state, which may have the panel supply on
  this->write_register_(IDLE_VALUE);
}

uint8_t EPaperParallelShiftRegister::configure_bus_(esp_lcd_rgb_panel_config_t &config) {
  // LE and STV come from the register, and SPH is the inverted data line, active for the pixel words
  config.hsync_gpio_num = GPIO_NUM_NC;
  config.de_gpio_num = GPIO_NUM_NC;
  for (size_t i = 0; i != this->register_pins_.size(); i++)
    config.data_gpio_nums[CONFIG_DATA_LINE + i] = static_cast<gpio_num_t>(this->register_pins_[i]);
  this->pixel_bits_ = INVERTED_BIT | (INVERTED_BIT << 16);
  this->start_bits_ = 0;
  // The register holds the same value through every frame, so the line words are built once
  ConfigRegister::latch(this->prefix_words_.data(), RUN_VALUE);
  this->line_prefix_words_ = ConfigRegister::LATCH_WORDS;
  this->line_prefix_ = reinterpret_cast<const uint32_t *>(this->prefix_words_.data());
  this->first_line_words_.resize((ConfigRegister::LATCH_WORDS + this->line_words_) / 2);
  ConfigRegister::first_line(reinterpret_cast<uint16_t *>(this->first_line_words_.data()), this->line_words_,
                             this->ckv_high_clocks_, RUN_VALUE, INVERTED_BIT, CKV_BIT);
  this->first_line_ = this->first_line_words_.data();
  // The LCD takes the register inputs over as it is set up, and holds them low while idle
  this->on_gpio_ = false;
  return this->sph_pin_;
}

void EPaperParallelShiftRegister::take_register_pins_() {
  for (int i = this->register_pins_.size() - 1; i >= 0; i--) {
    const auto pin = static_cast<gpio_num_t>(this->register_pins_[i]);
    gpio_set_level(pin, 0);
    esp_rom_gpio_pad_select_gpio(pin);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    esp_rom_gpio_connect_out_signal(pin, SIG_GPIO_OUT_IDX, false, false);
  }
  this->on_gpio_ = true;
}

void EPaperParallelShiftRegister::write_register_(uint8_t value) {
  // Usually between updates, with the LCD idle. When an update stops early, on a frame timeout or as the device
  // powers down, a frame may still be running.
  if (!this->on_gpio_)
    this->take_register_pins_();
  const auto data = static_cast<gpio_num_t>(this->register_pins_[0]);
  const auto clock = static_cast<gpio_num_t>(this->register_pins_[1]);
  const auto strobe = static_cast<gpio_num_t>(this->register_pins_[2]);
  // The same words the LCD sends, one at a time
  std::array<uint16_t, ConfigRegister::WRITE_WORDS> words;
  ConfigRegister::write(words.data(), value);
  for (uint16_t word : words) {
    gpio_set_level(data, (word & ConfigRegister::DATA_BIT) != 0);
    gpio_set_level(clock, (word & ConfigRegister::CLOCK_BIT) != 0);
    gpio_set_level(strobe, (word & ConfigRegister::STROBE_BIT) != 0);
  }
  gpio_set_level(strobe, 0);
  this->value_ = value;
}

void EPaperParallelShiftRegister::request_power_(bool on) {
  // The order and delays of the LilyGo driver, about 0.7 ms in all. On board v2.3 and v2.4 only the supply switch is
  // connected; the outputs named for the boost converter and the rails are not.
  uint8_t value = this->value_;
  if (on) {
    value = (value & ~CONFIG_POWER_DISABLE) | CONFIG_POWER_ENABLE;
    this->write_register_(value);
    delayMicroseconds(100);
    value |= CONFIG_NEG_POWER;
    this->write_register_(value);
    delayMicroseconds(500);
    value |= CONFIG_POS_POWER;
    this->write_register_(value);
    delayMicroseconds(100);
    this->write_register_(value | CONFIG_STV);
  } else {
    value &= ~CONFIG_POS_POWER;
    this->write_register_(value);
    delayMicroseconds(10);
    value &= ~CONFIG_NEG_POWER;
    this->write_register_(value);
    delayMicroseconds(100);
    value |= CONFIG_POWER_DISABLE;
    this->write_register_(value);
    this->write_register_(value & ~CONFIG_STV);
  }
}

void EPaperParallelShiftRegister::set_panel_outputs_(bool on) {
  constexpr uint8_t outputs = CONFIG_OE | CONFIG_MODE;
  this->write_register_(on ? this->value_ | outputs : this->value_ & ~outputs);
}

void EPaperParallelShiftRegister::prepare_frames_() {
  if (this->value_ != RUN_VALUE)
    ESP_LOGW(TAG, "Config register is 0x%02X before the frames, which write 0x%02X", this->value_, RUN_VALUE);
  // The strobe last, so the LCD drives it only once data and clock are its own
  for (size_t i = 0; i != this->register_pins_.size(); i++) {
    esp_rom_gpio_connect_out_signal(this->register_pins_[i], soc_lcd_rgb_signals[0].data_sigs[CONFIG_DATA_LINE + i],
                                    false, false);
  }
  this->on_gpio_ = false;
}

void EPaperParallelShiftRegister::powerdown_control_() {
  if (this->value_ & (CONFIG_POS_POWER | CONFIG_NEG_POWER))
    this->request_power_(false);
  // Every output low, as the LilyGo driver leaves the register for deep sleep, which also turns the supply off
  this->write_register_(0);
}

void EPaperParallelShiftRegister::dump_control_config_() {
  ESP_LOGCONFIG(TAG, "  Config register data pin: %u, clock pin: %u, strobe pin: %u", this->register_pins_[0],
                this->register_pins_[1], this->register_pins_[2]);
}

}  // namespace esphome::epaper_parallel
#endif  // USE_ESP32_VARIANT_ESP32S3
