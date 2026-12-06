#pragma once

#include "esphome/core/component.h"
#include "esphome/core/log.h"
#include "esphome/components/light/addressable_light.h"
#include "esphome/components/spi/spi.h"

namespace esphome::spi_led_strip {

ESPHOME_LOG_TAG(TAG, "spi_led_strip");

static constexpr size_t BUFFER_PADDING = 8;
/// SPI frame bytes: start frame, 4 bytes per LED and end frame
static constexpr size_t frame_size(uint16_t num_leds) { return num_leds * 4 + BUFFER_PADDING; }
/// The frame plus one effect byte per LED
static constexpr size_t buffer_bytes(uint16_t num_leds) { return frame_size(num_leds) + num_leds; }

/// Split 16-bit linear levels into one LED's 4 frame bytes: the global brightness byte, then blue, green and red.
/// The 5-bit global brightness is the smallest that keeps the levels within 8 bits, so that
/// (global / 31) * (level / 255) is as close to level16 / 65535 as 13 bits allow. A lit LED stays lit.
void encode_global_brightness(uint8_t *frame, uint16_t red, uint16_t green, uint16_t blue);

#ifdef USE_SPI_LED_STRIP_GLOBAL_BRIGHTNESS
/// Writes each LED's colour at 16 bits, split by encode_global_brightness() between the global brightness and
/// the colour levels. Raw levels are what the LED shows on an 8-bit scale at full global brightness.
class GlobalBrightnessColorAccessor final : public light::BufferColorAccessor {
 public:
  GlobalBrightnessColorAccessor(const light::ESPColorCorrection *color_correction)
      : BufferColorAccessor(nullptr, nullptr, {2, 1, 0, light::ChannelColors::RESERVED_WHITE}),
        color_correction_(color_correction) {}

  Color get(int32_t index) const override;
  uint8_t get_channel(int32_t index, uint8_t channel) const override;
  Color get_raw(int32_t index) const override;
  uint8_t get_channel_raw(int32_t index, uint8_t channel) const override;

  void set(int32_t index, Color color) override;
  void set_channel(int32_t index, uint8_t channel, uint8_t value) override;
  void set_raw(int32_t index, Color raw_color) override;
  void set_channel_raw(int32_t index, uint8_t channel, uint8_t raw_value) override;

 protected:
  /// The LED's 4 frame bytes, which start one byte before its colour data
  uint8_t *frame_(int32_t index) const { return this->color_data + index * 4 - 1; }

  const light::ESPColorCorrection *color_correction_;
};
#endif

class SpiLedStrip final : public light::AddressableLight,
                          public spi::SPIDevice<spi::BIT_ORDER_MSB_FIRST, spi::CLOCK_POLARITY_HIGH,
                                                spi::CLOCK_PHASE_TRAILING, spi::DATA_RATE_1MHZ> {
 public:
  SpiLedStrip(uint16_t num_leds);
  /// A word aligned block of buffer_bytes() bytes from cg.static_buffer(..., psram=True), nullptr if that failed.
  void set_buffer(uint8_t *buffer);
  void setup() override;
  float get_setup_priority() const override { return setup_priority::IO; }

  int32_t size() const override { return this->num_leds_; }

  light::LightTraits get_traits() override;

  void dump_config() override;

  void write_state(light::LightState *state) override;

  void clear_effect_data() override { this->internal_accessor_.clear_effect_data(this->num_leds_); }

#ifdef USE_SPI_LED_STRIP_GLOBAL_BRIGHTNESS
  void set_use_global_brightness(bool use_global_brightness) { this->use_global_brightness_ = use_global_brightness; }
#endif

 protected:
  light::CorrectedBufferColorAccessor internal_accessor_{
      nullptr, nullptr, {2, 1, 0, light::ChannelColors::RESERVED_WHITE}, &this->correction_};
#ifdef USE_SPI_LED_STRIP_GLOBAL_BRIGHTNESS
  GlobalBrightnessColorAccessor global_brightness_accessor_{&this->correction_};
#endif
  uint16_t num_leds_;
#ifdef USE_SPI_LED_STRIP_GLOBAL_BRIGHTNESS
  bool use_global_brightness_{false};
#endif
};

}  // namespace esphome::spi_led_strip
