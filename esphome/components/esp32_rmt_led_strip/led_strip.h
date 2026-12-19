#pragma once

#ifdef USE_ESP32

#include "esphome/components/light/addressable_light.h"
#include "esphome/components/light/channel_colors.h"
#include "esphome/components/light/light_output.h"
#include "esphome/core/color.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include "word_bytes.h"

#include <driver/gpio.h>
#include <esp_err.h>
#include <driver/rmt_tx.h>

namespace esphome::esp32_rmt_led_strip {

// A copy of the color data
struct LedParams {
  rmt_symbol_word_t bit0;
  rmt_symbol_word_t bit1;
  rmt_symbol_word_t reset;
};

class ESP32RMTLEDStripLightOutput final : public light::BufferedAddressableLight {
 public:
  ESP32RMTLEDStripLightOutput(uint16_t num_leds, light::ChannelColors channel_colors)
      : BufferedAddressableLight(channel_colors, num_leds) {}

  void setup() override;
  void loop() override;
  void write_state(light::LightState *state) override;
  float get_setup_priority() const override;

  void set_pin(uint8_t pin) { this->pin_ = pin; }
  void set_inverted(bool inverted) { this->invert_out_ = inverted; }
  void set_use_dma(bool use_dma) { this->use_dma_ = use_dma; }
  /// Buffers from cg.static_buffer() and cg.word_only_buffer(), nullptr if an allocation failed.
  void set_buffers(uint8_t *led_data, uint32_t *rmt_buf);

  /// Set a maximum refresh rate in µs as some lights do not like being updated too often.
  void set_max_refresh_rate(uint32_t interval_us) { this->max_refresh_rate_ = interval_us; }

  void set_led_params(uint32_t bit0_high, uint32_t bit0_low, uint32_t bit1_high, uint32_t bit1_low,
                      uint32_t reset_time_high, uint32_t reset_time_low);

  void set_rmt_symbols(uint32_t rmt_symbols) { this->rmt_symbols_ = rmt_symbols; }

  void dump_config() override;

 protected:
  uint8_t pin_;
  bool use_dma_{false};
  bool invert_out_{false};
  // An enabled channel holds a power management lock, so it is disabled while the strip is idle
  bool channel_enabled_{false};
  rmt_channel_handle_t channel_{nullptr};
  rmt_encoder_handle_t encoder_{nullptr};
  uint32_t *rmt_buf_{nullptr};
  LedParams params_;
  uint32_t rmt_symbols_{48};
  uint32_t last_refresh_{0};
  uint32_t max_refresh_rate_{0};
  // Worst-case wire time of one frame plus the reset gap, computed in setup()
  uint32_t frame_time_us_{0};
};

}  // namespace esphome::esp32_rmt_led_strip

#endif  // USE_ESP32
