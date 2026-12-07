#pragma once

#ifdef USE_BK72XX

#include "esphome/components/light/addressable_light.h"
#include "esphome/components/light/channel_colors.h"
#include "esphome/components/light/light_output.h"
#include "esphome/core/color.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

namespace esphome::beken_spi_led_strip {

/// 8 SPI bytes per color byte plus 2 * 64 bytes of padding
static constexpr size_t dma_buffer_bytes(size_t color_bytes) { return color_bytes * 8 + 2 * 64; }

class BekenSPILEDStripLightOutput final : public light::BufferedAddressableLight {
 public:
  /// `dma_buf` is a word aligned dma_buffer_bytes() block.
  BekenSPILEDStripLightOutput(uint8_t *led_data, uint8_t *dma_buf, uint16_t num_leds,
                              light::ChannelColors channel_colors)
      : BufferedAddressableLight(channel_colors, num_leds), dma_buf_(dma_buf) {
    this->internal_accessor_.set_buffer(led_data, num_leds);
  }

  void setup() override;
  void write_state(light::LightState *state) override;
  float get_setup_priority() const override;

  void set_pin(uint8_t pin) { this->pin_ = pin; }

  /// Set a maximum refresh rate in µs as some lights do not like being updated too often.
  void set_max_refresh_rate(uint32_t interval_us) { this->max_refresh_rate_ = interval_us; }

  void set_led_params(uint8_t bit0, uint8_t bit1, uint32_t spi_frequency);

  void dump_config() override;

 protected:
  uint8_t *dma_buf_;

  uint8_t pin_;

  uint32_t spi_frequency_{6666666};
  uint8_t bit0_{0xE0};
  uint8_t bit1_{0xFC};

  uint32_t last_refresh_{0};
  uint32_t max_refresh_rate_{0};
};

}  // namespace esphome::beken_spi_led_strip

#endif  // USE_BK72XX
