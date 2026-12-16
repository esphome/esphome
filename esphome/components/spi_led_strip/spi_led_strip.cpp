#include "spi_led_strip.h"
#include "esphome/core/helpers.h"

#ifdef USE_SPI_LED_STRIP_GLOBAL_BRIGHTNESS
#include <algorithm>
#endif

namespace esphome::spi_led_strip {

constexpr size_t COLOR_DATA_OFFSET = 5;

#ifdef USE_SPI_LED_STRIP_GLOBAL_BRIGHTNESS
/// The top 3 bits of an LED's first frame byte, above its 5-bit global brightness
constexpr uint8_t FRAME_START = 0xE0;
constexpr uint8_t GLOBAL_BRIGHTNESS_MAX = 31;

/// Whether a 16-bit level is below the lowest step, (1 / 31) * (1 / 255), where it rounds to an 8-bit level of 0
static inline bool below_lowest_step(uint32_t level) { return level * GLOBAL_BRIGHTNESS_MAX + 257 / 2 < 257; }

void encode_global_brightness(uint8_t *frame, uint16_t red, uint16_t green, uint16_t blue) {
  const uint16_t peak = std::max({red, green, blue});
  if (peak == 0) {
    frame[0] = FRAME_START;
    frame[1] = frame[2] = frame[3] = 0;
    return;
  }
  // The smallest global brightness that keeps the peak within 255: ceil(peak * 31 / 65535), 1 to 31
  const uint32_t global = (peak * uint32_t(GLOBAL_BRIGHTNESS_MAX) + 65534) / 65535;
  // level8 = round(level16 * 31 / (257 * global)); at full global brightness this is (level16 + 128) / 257
  const uint32_t divisor = 257 * global;
  const uint16_t levels[3] = {blue, green, red};
  frame[0] = FRAME_START | global;
  for (size_t i = 0; i < 3; i++) {
    uint32_t level = std::min<uint32_t>((levels[i] * uint32_t(GLOBAL_BRIGHTNESS_MAX) + divisor / 2) / divisor, 255);
    // Only a peak below the lowest step rounds to 0, and the strongest channels must keep the LED lit
    if (levels[i] == peak && below_lowest_step(peak))
      level = 1;
    frame[i + 1] = level;
  }
}

/// The frame byte of a channel: blue, green and red follow the global brightness byte
static inline uint8_t frame_offset(uint8_t channel) { return 3 - channel; }

/// One channel's 16-bit linear level, (global / 31) * level8 * 257
static inline uint16_t frame_level_16(const uint8_t *frame, uint8_t channel) {
  return (frame[frame_offset(channel)] * uint32_t(frame[0] & GLOBAL_BRIGHTNESS_MAX) * 257 + 15) / 31;
}

/// One channel's level on an 8-bit scale at full global brightness, rounded, with a lit channel at least 1
static inline uint8_t frame_level_8(const uint8_t *frame, uint8_t channel) {
  const uint8_t level = frame[frame_offset(channel)];
  if (level == 0)
    return 0;
  return std::max<uint32_t>((level * uint32_t(frame[0] & GLOBAL_BRIGHTNESS_MAX) + 15) / 31, 1);
}

/// Write a colour into one LED's frame. Below the lowest step every channel rounds to 0, and the 16-bit levels are
/// too coarse to tell which channels are the strongest: light the ones the 8-bit correction keeps lit for a dark pixel.
static void write_color(const light::ESPColorCorrection *correction, uint8_t *frame, Color color) {
  const uint16_t red = correction->color_correct_channel_16(COLOR_CHANNEL_R, color.red);
  const uint16_t green = correction->color_correct_channel_16(COLOR_CHANNEL_G, color.green);
  const uint16_t blue = correction->color_correct_channel_16(COLOR_CHANNEL_B, color.blue);
  const uint32_t peak = std::max({red, green, blue});
  if (peak != 0 && below_lowest_step(peak)) {
    color.white = 0;
    const Color dark = correction->color_correct(color);
    frame[0] = FRAME_START | 1;
    frame[frame_offset(COLOR_CHANNEL_R)] = dark.red;
    frame[frame_offset(COLOR_CHANNEL_G)] = dark.green;
    frame[frame_offset(COLOR_CHANNEL_B)] = dark.blue;
    return;
  }
  encode_global_brightness(frame, red, green, blue);
}

/// Whether a colour writes exactly this frame
static bool writes_frame(const light::ESPColorCorrection *correction, const uint8_t *frame, Color color) {
  uint8_t written[4];
  write_color(correction, written, color);
  return std::equal(written, written + 4, frame);
}

/// The smallest value that lights a channel at all, or 0 if none does
static uint8_t lowest_lit_value(const light::ESPColorCorrection *correction, uint8_t channel) {
  if (correction->color_correct_channel_16(channel, 255) == 0)
    return 0;
  uint32_t lo = 1;
  uint32_t hi = 255;
  while (lo < hi) {
    const uint32_t mid = (lo + hi) / 2;
    if (correction->color_correct_channel_16(channel, mid) != 0) {
      hi = mid;
    } else {
      lo = mid + 1;
    }
  }
  return lo;
}

/// Whether a frame is at the lowest step, where every lit channel shows the same level
static inline bool at_lowest_step(const uint8_t *frame) {
  return (frame[0] & GLOBAL_BRIGHTNESS_MAX) == 1 && std::max({frame[1], frame[2], frame[3]}) == 1;
}

Color GlobalBrightnessColorAccessor::get(int32_t index) const {
  const uint8_t *frame = this->frame_(index);
  const auto *correction = this->color_correction_;
  Color color(correction->color_uncorrect_channel_16(COLOR_CHANNEL_R, frame_level_16(frame, COLOR_CHANNEL_R)),
              correction->color_uncorrect_channel_16(COLOR_CHANNEL_G, frame_level_16(frame, COLOR_CHANNEL_G)),
              correction->color_uncorrect_channel_16(COLOR_CHANNEL_B, frame_level_16(frame, COLOR_CHANNEL_B)), 0);
  if (!at_lowest_step(frame) || writes_frame(correction, frame, color))
    return color;
  // At the lowest step every lit channel shows the same level, and set() picks them by strength (value * max
  // brightness), so channels decoded one at a time can come back too weak to light, or at strengths that light a
  // different set. Try the lit channels at a few common strengths and keep the first that writes the same frame.
  const Color &max_brightness = correction->get_max_brightness();
  // The weakest and strongest decoded channel, and the lowest and highest strength that lights a channel
  uint32_t weakest = UINT32_MAX;
  uint32_t strongest = 0;
  uint32_t lowest_lit = UINT32_MAX;
  uint32_t highest_lit = 0;
  for (uint8_t channel = COLOR_CHANNEL_R; channel <= COLOR_CHANNEL_B; channel++) {
    const uint32_t max = max_brightness[channel];
    if (frame[frame_offset(channel)] == 0 || max == 0)
      continue;
    if (color[channel] != 0) {
      weakest = std::min(weakest, color[channel] * max);
      strongest = std::max(strongest, color[channel] * max);
    }
    const uint8_t lit = lowest_lit_value(correction, channel);
    if (lit != 0) {
      lowest_lit = std::min(lowest_lit, lit * max);
      highest_lit = std::max(highest_lit, lit * max);
    }
  }
  const uint32_t strengths[4] = {weakest, strongest, lowest_lit, highest_lit};
  for (const uint32_t strength : strengths) {
    if (strength == 0 || strength == UINT32_MAX)
      continue;
    Color candidate(0, 0, 0, 0);
    for (uint8_t channel = COLOR_CHANNEL_R; channel <= COLOR_CHANNEL_B; channel++) {
      const uint32_t max = max_brightness[channel];
      if (frame[frame_offset(channel)] != 0 && max != 0)
        candidate[channel] = std::min<uint32_t>((strength + max - 1) / max, 255);
    }
    if (writes_frame(correction, frame, candidate))
      return candidate;
  }
  return color;
}

uint8_t GlobalBrightnessColorAccessor::get_channel(int32_t index, uint8_t channel) const {
  if (channel > COLOR_CHANNEL_B)
    return 0;
  const uint8_t *frame = this->frame_(index);
  if (at_lowest_step(frame))
    return this->get(index)[channel];
  return this->color_correction_->color_uncorrect_channel_16(channel, frame_level_16(frame, channel));
}

Color GlobalBrightnessColorAccessor::get_raw(int32_t index) const {
  const uint8_t *frame = this->frame_(index);
  return Color(frame_level_8(frame, COLOR_CHANNEL_R), frame_level_8(frame, COLOR_CHANNEL_G),
               frame_level_8(frame, COLOR_CHANNEL_B), 0);
}

uint8_t GlobalBrightnessColorAccessor::get_channel_raw(int32_t index, uint8_t channel) const {
  if (channel > COLOR_CHANNEL_B)
    return 0;
  return frame_level_8(this->frame_(index), channel);
}

void GlobalBrightnessColorAccessor::set(int32_t index, Color color) {
  write_color(this->color_correction_, this->frame_(index), color);
}

void GlobalBrightnessColorAccessor::set_channel(int32_t index, uint8_t channel, uint8_t value) {
  if (channel > COLOR_CHANNEL_B)
    return;
  // The channels share the global brightness, so the pixel is written whole, by the rules set() uses
  Color color = this->get(index);
  color[channel] = value;
  this->set(index, color);
}

void GlobalBrightnessColorAccessor::set_raw(int32_t index, Color raw_color) {
  uint8_t *frame = this->frame_(index);
  frame[0] = FRAME_START | GLOBAL_BRIGHTNESS_MAX;
  frame[frame_offset(COLOR_CHANNEL_R)] = raw_color.red;
  frame[frame_offset(COLOR_CHANNEL_G)] = raw_color.green;
  frame[frame_offset(COLOR_CHANNEL_B)] = raw_color.blue;
}

void GlobalBrightnessColorAccessor::set_channel_raw(int32_t index, uint8_t channel, uint8_t raw_value) {
  if (channel > COLOR_CHANNEL_B)
    return;
  // Split again from the 16-bit levels, so the other channels keep their levels and the global brightness
  // only changes when this channel needs it to
  uint8_t *frame = this->frame_(index);
  uint16_t levels[3] = {frame_level_16(frame, COLOR_CHANNEL_R), frame_level_16(frame, COLOR_CHANNEL_G),
                        frame_level_16(frame, COLOR_CHANNEL_B)};
  levels[channel] = raw_value * 257;
  encode_global_brightness(frame, levels[COLOR_CHANNEL_R], levels[COLOR_CHANNEL_G], levels[COLOR_CHANNEL_B]);
}
#endif

SpiLedStrip::SpiLedStrip(uint16_t num_leds)
    : BufferedAddressableLight({2, 1, 0, light::ChannelColors::RESERVED_WHITE}, num_leds) {}
void SpiLedStrip::set_buffer(uint8_t *buffer) {
  if (buffer == nullptr)
    return;
  this->internal_accessor_.color_data = buffer + COLOR_DATA_OFFSET;
  this->internal_accessor_.effect_data = buffer + frame_size(this->num_leds_);
#ifdef USE_SPI_LED_STRIP_GLOBAL_BRIGHTNESS
  this->global_brightness_accessor_.color_data = this->internal_accessor_.color_data;
  this->global_brightness_accessor_.effect_data = this->internal_accessor_.effect_data;
#endif
}
void SpiLedStrip::setup() {
  if (!this->setup_check(this->internal_accessor_.color_data != nullptr, LOG_STR(ESP_LOG_MSG_ALLOC_FAIL)))
    return;
  uint8_t *buf = this->internal_accessor_.color_data - COLOR_DATA_OFFSET;
  memset(buf, 0xFF, frame_size(this->num_leds_));
  memset(buf, 0, 4);
  this->accessor_ = &this->internal_accessor_;
#ifdef USE_SPI_LED_STRIP_GLOBAL_BRIGHTNESS
  if (this->use_global_brightness_)
    this->accessor_ = &this->global_brightness_accessor_;
#endif

  this->spi_setup();
}
void SpiLedStrip::dump_config() {
  esph_log_config(TAG,
                  "SPI LED Strip:\n"
                  "  LEDs: %d",
                  this->num_leds_);
#ifdef USE_SPI_LED_STRIP_GLOBAL_BRIGHTNESS
  esph_log_config(TAG, "  Global brightness: %s", this->use_global_brightness_ ? "per LED" : "fixed");
#endif
  if (this->data_rate_ >= spi::DATA_RATE_1MHZ) {
    esph_log_config(TAG, "  Data rate: %uMHz", (unsigned) (this->data_rate_ / 1000000));
  } else {
    esph_log_config(TAG, "  Data rate: %ukHz", (unsigned) (this->data_rate_ / 1000));
  }
}
void SpiLedStrip::write_state(light::LightState *state) {
  if (this->is_failed())
    return;
  uint8_t *buffer = this->internal_accessor_.color_data - COLOR_DATA_OFFSET;
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  {
    char strbuf[49];  // format_hex_pretty_size(16) = 48, fits 16 bytes
    size_t len = std::min(frame_size(this->num_leds_), (size_t) 16);
    format_hex_pretty_to(strbuf, sizeof(strbuf), buffer, len, ' ');
    esph_log_v(TAG, "write_state: buf = %s", strbuf);
  }
#endif
  this->enable();
  this->write_array(buffer, frame_size(this->num_leds_));
  this->disable();
}
}  // namespace esphome::spi_led_strip
