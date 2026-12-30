#pragma once

#include "esphome/components/display/display.h"
#include "esphome/components/i2c/i2c.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/time.h"

namespace esphome::ht16k33_char {

// Number of digits controlled by each chip. This could be as large as 8, but I have never seen any real devices that
// are not 4.
static constexpr uint8_t DIGITS_PER_CHIP = 4;

/// Defines how the board is wired to the chip. This is written by the python code and stored in flash.
///   `font`:   Defines which segments to light for ASCII characters from ' ' to '~'.
///             One byte each for 7-segment displays, two bytes for 14-segment devices.
///   'marks':  Marks are characters that light a separate LED instead of taking a digit.
///             Each word holds, from the low byte up: the mark character, the digit it sits in front
///             of (0 to DIGITS_PER_CHIP), the RAM byte and the bits to set; 0 ends the table.
///   `digits`: defines which ram address controls which digit. The first digit is the leftmost.
///   `wide`:   set to `true` to use a 16-bit font table. 14 segment displays are wide.
///   'wiring_type': Used to identify different types of devices. Changes how the segments of the font are
///                  written to the display buffer.
struct Layout {
  const uint8_t *font;
  const uint32_t *marks;
  uint8_t digits[DIGITS_PER_CHIP];
  bool wide;
  uint8_t wiring_type;
};

class HT16K33CharDisplay;
using ht16k33_char_writer_t = display::DisplayWriter<HT16K33CharDisplay>;

class HT16K33CharDisplay final : public PollingComponent, public i2c::I2CDevice {
 public:
  /// Class initializer
  ///   `message`: a pointer to the message buffer
  ///   `capacity': The max size of the message buffer
  ///   `intensity': The initial brightness of the display (0-15)
  ///   `layout`: a pointer to the layout struct that defines how the device is setup
  HT16K33CharDisplay(char *message, uint8_t capacity, uint8_t intensity, const Layout *layout)
      : message_(message), layout_(layout), capacity_(capacity), intensity_(intensity) {}

  void setup() override;
  void update() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::PROCESSOR; }

  void set_writer(ht16k33_char_writer_t &&writer) { this->writer_ = writer; }
  void set_intensity(uint8_t intensity);
#ifdef HT16K33_CHAR_SECONDARY_COUNT
  void add_secondary_display(uint8_t address) { this->secondary_addresses_.push_back(address); }
#endif
#ifdef USE_HT16K33_CHAR_GLYPH_OVERRIDES
  /// Adds a character to the override list. If no overrides are defined in Python, this function is removed.
  ///   The low two bytes of `glyphs` is the character to add.
  //    The high two bytes of `glyphs` is the segments definition
  /// The override list is stored in flash on every platform.
  void set_glyph_overrides(const uint32_t *glyphs) { this->glyph_overrides_ = glyphs; }
#endif

  /// Clears the message by setting its length to 0. This is called before executing the lambda code.
  void clear() { this->length_ = 0; }

  /// Write string `str` to position `pos` in the message buffer. All other write functions eventually use this one.
  ///   Returns the bytes written.
  ///   NOTE: this is where we enforce that the string written does not exceede the max allowable message length.
  uint8_t print(uint8_t pos, const char *str);
  uint8_t print(const char *str) { return this->print(0, str); }
  uint8_t printf(uint8_t pos, const char *format, ...) __attribute__((format(printf, 3, 4)));
  uint8_t printf(const char *format, ...) __attribute__((format(printf, 2, 3)));
  uint8_t strftime(uint8_t pos, const char *format, ESPTime time) __attribute__((format(strftime, 3, 0)));
  uint8_t strftime(const char *format, ESPTime time) __attribute__((format(strftime, 2, 0))) {
    return this->strftime(0, format, time);
  }

  /// Displays a clock in the format HH:MM at position `pos`.
  ///   `show_leading_zero`: Shows the leading zero before hours with a single digit (ex: 02:30).
  ///                        Setting this to `false` will hide that leading zero, but will not change the size of the
  ///                        clock display.
  ///   `use_ampm`: Set to `true` to display the time in AM or PM (ex: displays 02:00 instead of 14:00)
  ///   `time`: the current time object.
  uint8_t clock_display(uint8_t pos, bool show_leading_zero, bool use_ampm, ESPTime time);

  /// Set blink rate independent of the CPU. Valid values for `blink` are:
  ///   `0`: steady
  ///   `1`: 2 Hz
  ///   `2`: 1 Hz
  ///   `3`: 0.5 Hz
  void set_blink(uint8_t blink);
  /// Turn the display on or off
  void display_power(bool power_status);
  /// Stop the oscillator, the lowest power state; before setup only the value is kept
  void display_standby(bool standby);
  /// Clear the display memory; the next update redraws the message
  void blank();

 protected:
  uint8_t chip_count_() const {
#ifdef HT16K33_CHAR_SECONDARY_COUNT
    return 1 + this->secondary_addresses_.size();
#else
    return 1;
#endif
  }
  uint8_t chip_address_(uint8_t chip) const {
#ifdef HT16K33_CHAR_SECONDARY_COUNT
    if (chip > 0)
      return this->secondary_addresses_[chip - 1];
#endif
    return this->address_;
  }
  // Note: this template function appears to be inlined when used. This means that variables defined outisde its scope
  // are accessable inside.
  template<typename F> void for_each_chip_(F &&f) {
    for (uint8_t chip = 0, count = this->chip_count_(); chip < count; chip++)
      f(this->chip_address_(chip));
  }
  uint8_t system_setup_command_() const;
  uint8_t display_setup_command_() const;
  bool write_all_(uint8_t command);
  /// Send a command to every chip once set up, and report the result
  void send_(uint8_t command);
  /// Draw the first length bytes of the message; the chips it does not reach are cleared
  bool write_frames_(uint8_t length);
  uint16_t find_segments_(const Layout &layout, uint32_t codepoint) const;
  uint32_t find_mark_(const uint32_t *marks, uint32_t codepoint, uint8_t position) const;
  uint8_t vprintf_(uint8_t pos, const char *format, va_list arg);

  char *const message_;         // The message buffer
  const Layout *const layout_;  // Pointer to the device layout struct stored in flash. Note: this struct needs to be
                                // read into ram before it can be used.
  const uint8_t capacity_;      // The length of the message buffer
  uint8_t length_{0};           // The length of the message in the buffer
  uint8_t intensity_;           // The brightness of the display 0 (dimmest) to 15 (brightest)
  uint8_t display_setup_{
      1};  // Display setup register: on bit and blink rate; bit 7 remembers standby, which the register does not use
  ht16k33_char_writer_t writer_{};
#ifdef HT16K33_CHAR_SECONDARY_COUNT
  StaticVector<uint8_t, HT16K33_CHAR_SECONDARY_COUNT> secondary_addresses_;
#endif
#ifdef USE_HT16K33_CHAR_GLYPH_OVERRIDES
  const uint32_t *glyph_overrides_{nullptr};
#endif
};

}  // namespace esphome::ht16k33_char
