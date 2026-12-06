#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "esphome/components/light/addressable_light.h"
#include "esphome/components/light/channel_colors.h"
#include "esphome/components/light/color_mode.h"
#include "esphome/components/light/light_traits.h"
#include "esphome/components/light/light_state.h"
#include "esphome/core/color.h"

namespace esphome::light::testing {

namespace {

class BufferedStrip final : public BufferedAddressableLight {
 public:
  BufferedStrip(ChannelColors channel_colors, uint16_t num_leds) : BufferedAddressableLight(channel_colors, num_leds) {}
  void write_state(LightState *state) override {}
  void use_buffer(uint8_t *buffer) {
    this->internal_accessor_.set_buffer(buffer, this->num_leds_);
    this->accessor_ = &this->internal_accessor_;
  }
  using BufferedAddressableLight::get_buffer_size_;
};

// Sets its LED count after construction, like fastled's add_leds()
class LateCountStrip final : public BufferedAddressableLight {
 public:
  LateCountStrip() : BufferedAddressableLight(ChannelColors{2, 1, 0}) {}
  void write_state(LightState *state) override {}
  void add_leds(uint16_t num_leds) { this->num_leds_ = num_leds; }
  using BufferedAddressableLight::get_buffer_size_;
};

}  // namespace

TEST(BufferedAddressableLight, Rgb) {
  BufferedStrip strip(ChannelColors{0, 1, 2}, 4);
  EXPECT_EQ(strip.size(), 4);
  EXPECT_EQ(strip.get_buffer_size_(), 12u);
  EXPECT_TRUE(strip.get_traits().supports_color_mode(ColorMode::RGB));
  // No buffer yet: clearing the effect data does nothing
  strip.clear_effect_data();
}

TEST(BufferedAddressableLight, CountSetLater) {
  LateCountStrip strip;
  strip.add_leds(6);
  EXPECT_EQ(strip.size(), 6);
  EXPECT_EQ(strip.get_buffer_size_(), 18u);
  EXPECT_TRUE(strip.get_traits().supports_color_mode(ColorMode::RGB));
}

TEST(BufferedAddressableLight, Rgbw) {
  BufferedStrip strip(ChannelColors{1, 0, 2, 3}, 5);
  EXPECT_EQ(strip.size(), 5);
  EXPECT_EQ(strip.get_buffer_size_(), 20u);
  EXPECT_TRUE(strip.get_traits().supports_color_mode(ColorMode::RGB_WHITE));
}

TEST(BufferedAddressableLight, ReservedWhiteCorrectedBuffer) {
  BufferedStrip strip(ChannelColors{1, 0, 2, ChannelColors::RESERVED_WHITE}, 2);
  EXPECT_EQ(strip.size(), 2);
  EXPECT_EQ(strip.get_buffer_size_(), 8u);
  EXPECT_EQ(strip.get_traits().get_supported_color_modes().size(), 1u);

  std::array<uint8_t, 10> buf{};
  strip.use_buffer(buf.data());
  strip.set_correction(0.5f, 1.0f, 1.0f);
  strip[1].set(Color(200, 20, 30));
  strip[0].set_effect_data(7);
  strip[1].set_effect_data(9);
  // Red goes through the strip's color correction; GRBX order
  EXPECT_EQ(buf, (std::array<uint8_t, 10>{0, 0, 0, 0, 20, 100, 30, 0, 7, 9}));
  strip.clear_effect_data();
  EXPECT_EQ(buf[8], 0);
  EXPECT_EQ(buf[9], 0);
  EXPECT_EQ(buf[5], 100);
}

}  // namespace esphome::light::testing
