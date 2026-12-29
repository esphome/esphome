#include "ht16k33_char.h"

#include "esphome/components/unicode/unicode.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cstdarg>
#include <cstring>

namespace esphome::ht16k33_char {

ESPHOME_LOG_TAG(TAG, "display.ht16k33_char");

// Commands; the low bits carry the argument
static constexpr uint8_t COMMAND_DISPLAY_DATA = 0x00;
static constexpr uint8_t COMMAND_SYSTEM_SETUP = 0x20;   // bit 0 runs the oscillator
static constexpr uint8_t COMMAND_DISPLAY_SETUP = 0x80;  // bit 0 turns the display on, bits 1 and 2 pick the blink rate
static constexpr uint8_t BLINK_MASK = 0x06;
static constexpr uint8_t DISPLAY_SETUP_MASK = 0x07;
static constexpr uint8_t STANDBY_FLAG = 0x80;     // kept in display_setup_, not sent
static constexpr uint8_t COMMAND_DIMMING = 0xE0;  // bits 0 to 3 are the duty cycle, 1/16 to 16/16
static constexpr uint8_t OSCILLATOR_ON = 0x01;
static constexpr uint8_t DISPLAY_ON = 0x01;
static constexpr uint8_t MAX_BLINK = 3;
static constexpr uint8_t MAX_INTENSITY = 15;

// MAX_BUFFER_LENGTH in display.py plus the terminator. This is the size of the buffer used for printf type functions.
//    TODO: Should this ever be bigger than this->capacity?
//    TODO: Can the printf functions write directly to the message buffer to remove the need for this?
static constexpr size_t FORMAT_BUFFER_SIZE = 64 + 1;

// A frame consists of:
//  - One byte for the address of the first byte in display memory to write (typically 0)
//  - 16 bytes of display memory
// static constexpr uint8_t DISPLAY_RAM_SIZE = 16;
static constexpr uint8_t FRAME_SIZE = 16 + 1;

void HT16K33CharDisplay::setup() {
  // Cleared before the display turns on, so a message from before an MCU-only reboot never shows
  if (!this->write_all_(this->system_setup_command_()) || !this->write_frames_(0) ||
      !this->write_all_(this->display_setup_command_()) || !this->write_all_(COMMAND_DIMMING | this->intensity_)) {
    this->mark_failed(LOG_STR(ESP_LOG_MSG_COMM_FAIL));
  }
}

// Called at update interval to update the message on the display
// TODO: if the display message is static, don't do anything here.
void HT16K33CharDisplay::update() {
  if (this->writer_.has_value()) {
    this->clear();
    (*this->writer_)(*this);
  }
  this->status_comm_result(this->write_frames_(this->length_));
  // ESP_LOGD("ht16k33_dev", "in update");
}

void HT16K33CharDisplay::dump_config() {
  ESP_LOGCONFIG(TAG,
                "HT16K33 Character Display:\n"
                "  Message buffer: %u bytes\n"
                "  Intensity: %u",
                this->capacity_, this->intensity_);
  LOG_I2C_DEVICE(this);
#ifdef HT16K33_CHAR_SECONDARY_COUNT
  for (uint8_t address : this->secondary_addresses_) {
    ESP_LOGCONFIG(TAG, "  Secondary address: 0x%02X", address);
  }
#endif
  LOG_UPDATE_INTERVAL(this);
}

// Returns the system setup command. This should be sent to the device during initialization and if the device goes
// into/out of standby.
uint8_t HT16K33CharDisplay::system_setup_command_() const {
  return COMMAND_SYSTEM_SETUP | ((this->display_setup_ & STANDBY_FLAG) ? 0 : OSCILLATOR_ON);
}

// Returns the display setup command. This turns the display on or off and sets up the blink rates.
//  The class variable this->display_setup_ stores the desired state of the device.
uint8_t HT16K33CharDisplay::display_setup_command_() const {
  return COMMAND_DISPLAY_SETUP | (this->display_setup_ & DISPLAY_SETUP_MASK);
}

// Writes `command` to all chips. Does not check if the device is ready first.
//  This should be used during initialization only.
bool HT16K33CharDisplay::write_all_(uint8_t command) {
  bool ok = true;
  this->for_each_chip_([&](uint8_t address) {
    if (this->bus_->write(address, &command, 1) != i2c::ERROR_OK)
      ok = false;
  });
  return ok;
}

// Writes `command` to all chips. Checks if the device is ready before sending.
//  Use this for sending commands to the chip after initialization.
void HT16K33CharDisplay::send_(uint8_t command) {
  if (this->is_ready())
    this->status_comm_result(this->write_all_(command));
}

// Finds the segments to display for a given codepoint.
//  This function starts by checking for glyph overrides, so if a standard font character
//  is overridden, the overridden value will be returned.
uint16_t HT16K33CharDisplay::find_segments_(const Layout &layout, uint32_t codepoint) const {
#ifdef USE_HT16K33_CHAR_GLYPH_OVERRIDES
  // The define is global; a display without add_characters has no table
  if (this->glyph_overrides_ != nullptr) {
    for (const uint32_t *entry = this->glyph_overrides_; *entry != 0; entry++) {
      if ((*entry & 0xFFFF) == codepoint)
        return *entry >> 16;
    }
  }
#endif
  if (codepoint < ' ' || codepoint > '~')
    return 0;
  // return progmem_read_byte(&FONT[codepoint - ' ']);
  const uint8_t *glyph = layout.font + (codepoint - ' ');
#ifdef USE_HT16K33_CHAR_WIDE_FONT
  // The define is global; a narrow board in the same configuration takes the other path
  if (layout.wide) {
    glyph += codepoint - ' ';
    return encode_uint16(progmem_read_byte(glyph + 1), progmem_read_byte(glyph));
  }
#endif
  // ESP_LOGD("ht16k33_dev", "not wide");
  return progmem_read_byte(glyph);
}

// Checks if the given `codepoint` represents a mark and if it is valid at the given `position` on the display
// Returns:
//   - The packed mark defition if `codepoint` is a valid mark at this `position`
//   - Codepoint if `codepoint` is a valid mark, but not at this `position`
//   - Zero if `codepoint` is not a mark
uint32_t HT16K33CharDisplay::find_mark_(const uint32_t *marks, uint32_t codepoint, uint8_t position) const {
  uint32_t found = 0;
  for (; *marks != 0; marks++) {
    if ((*marks & 0xFF) != codepoint)
      continue;
    if ((*marks >> 8 & 0xFF) == position)
      return *marks;
    found = codepoint;
  }
  return found;
}

// Write the message buffer to the displays
bool HT16K33CharDisplay::write_frames_(uint8_t length) {
  uint8_t pos = 0;  // Position in the message, starts at 0
  bool ok = true;
  Layout layout;
  progmem_memcpy(&layout, this->layout_,
                 sizeof(layout));  // In order to use the layout struct, we need to copy it into ram.

  // ESP_LOGD("ht16k33_dev", "in write frames");

  this->for_each_chip_([&](uint8_t address) {
    uint8_t frame[FRAME_SIZE] = {COMMAND_DISPLAY_DATA};
    uint8_t *ram = frame + 1;
    uint8_t digit = 0;
    while (pos < length) {
      size_t consumed;

      // Find the next character to display
      uint32_t codepoint = unicode::extract_unicode_codepoint(this->message_ + pos, &consumed);
      if (consumed == 0) {
        // We reached the end of the string and did not find a valid character
        consumed = 1;
        codepoint = 0;
      }

      // Check if the extracted character is a 'mark'. Marks are displayed with dedicated LEDs and do not count against
      // the display digits.
      const uint32_t mark = this->find_mark_(layout.marks, codepoint, digit);
      if (mark >> 24 != 0) {
        // Extracted character is a mark
        ram[mark >> 16 & 0xFF] |= mark >> 24;
      } else if (digit == DIGITS_PER_CHIP) {
        // We have reached the end of the chip. This character will be displayed on the next display if present.
        // Note: this occurs after the check for mark. This is because the mark is displayed before the digit
        //       That means that a period mark at the last position would be at digit=4 (the 5th position).k
        break;
      } else {  // if (mark == 0) {
        // Extracted character is a normal character, display it at this digit location and increase digit location.
        uint16_t segments = this->find_segments_(layout, codepoint);
        // ESP_LOGD("ht16k33_dev", "character %c: %d", (char)codepoint, segments);

        if (layout.wiring_type == 0) {
          // Adafruit wiring. TODO: make these defines?
          // ESP_LOGD("ht16k33_dev", "Adafruit wiring");
          // ESP_LOGD("ht16k33_dev", "character %c: %d at digit %d", (char) codepoint, segments, digit);
          const uint8_t at = layout.digits[digit++];
          ram[at] |= segments;
#ifdef USE_HT16K33_CHAR_WIDE_FONT
          if (layout.wide)
            ram[at + 1] |= segments >> 8;
#endif
        }

        else if (layout.wiring_type == 1) {
          // Sparkfun wiring (Sparkfun only makes wide devices)
          // ESP_LOGD("ht16k33_dev", "Sparkfun wiring");
          // ESP_LOGD("ht16k33_dev", "character %c: %d at digit %u", (char)codepoint, segments, digit);
          const uint8_t at = layout.digits[digit];
          for (uint8_t i = 0; i < 7; i++) {
            // i counts through the com positions
            ram[i * 2] |= ((segments >> i) & 0x01) << (at);
            ram[i * 2] |= ((segments >> (i + 7)) & 0x01) << (at + 4);
          }
          digit = digit + 1;
        }
      }
      // Move to the next position in the message
      pos += consumed;
    }
    if (this->bus_->write(address, frame, FRAME_SIZE) != i2c::ERROR_OK)
      ok = false;
  });
  return ok;
}

uint8_t HT16K33CharDisplay::print(uint8_t pos, const char *str) {
  if (pos >= this->capacity_)
    return 0;
  if (pos > this->length_)
    memset(this->message_ + this->length_, ' ', pos - this->length_);
  uint8_t len = std::min<size_t>(strlen(str), this->capacity_ - pos);
  // Do not cut a multi-byte character; continuation bytes are 10xxxxxx
  while (len > 0 && (str[len] & 0xC0) == 0x80)
    len--;
  memcpy(this->message_ + pos, str, len);
  this->length_ = std::max<uint8_t>(this->length_, pos + len);
  this->message_[this->length_] = '\0';
  return len;
}

uint8_t HT16K33CharDisplay::vprintf_(uint8_t pos, const char *format, va_list arg) {
  char buffer[FORMAT_BUFFER_SIZE];
  if (vsnprintf(buffer, sizeof(buffer), format, arg) <= 0)
    return 0;
  return this->print(pos, buffer);
}

uint8_t HT16K33CharDisplay::printf(uint8_t pos, const char *format, ...) {
  va_list arg;
  va_start(arg, format);
  const uint8_t written = this->vprintf_(pos, format, arg);
  va_end(arg);
  return written;
}

uint8_t HT16K33CharDisplay::printf(const char *format, ...) {
  va_list arg;
  va_start(arg, format);
  const uint8_t written = this->vprintf_(0, format, arg);
  va_end(arg);
  return written;
}

uint8_t HT16K33CharDisplay::strftime(uint8_t pos, const char *format, ESPTime time) {
  char buffer[FORMAT_BUFFER_SIZE];
  if (time.strftime(buffer, sizeof(buffer), format) == 0)
    return 0;
  return this->print(pos, buffer);
}

uint8_t HT16K33CharDisplay::clock_display(uint8_t pos, bool show_leading_zero, bool use_ampm, ESPTime time) {
  char buffer[6];
  if (time.strftime(buffer, sizeof(buffer), use_ampm ? "%I:%M" : "%H:%M") == 0)
    return 0;
  if (!show_leading_zero && buffer[0] == '0')
    buffer[0] = ' ';
  return this->print(pos, buffer);
}

void HT16K33CharDisplay::set_intensity(uint8_t intensity) {
  this->intensity_ = std::min(intensity, MAX_INTENSITY);
  this->send_(COMMAND_DIMMING | this->intensity_);
}

void HT16K33CharDisplay::set_blink(uint8_t blink) {
  if (blink > MAX_BLINK)
    blink = 0;
  this->display_setup_ = (this->display_setup_ & ~BLINK_MASK) | (blink << 1);
  this->send_(this->display_setup_command_());
}

void HT16K33CharDisplay::display_power(bool power_status) {
  assign_bits(this->display_setup_, DISPLAY_ON, power_status);
  this->send_(this->display_setup_command_());
}

void HT16K33CharDisplay::display_standby(bool standby) {
  assign_bits(this->display_setup_, STANDBY_FLAG, standby);
  this->send_(this->system_setup_command_());
}

void HT16K33CharDisplay::blank() {
  if (this->is_ready())
    this->status_comm_result(this->write_frames_(0));
}

}  // namespace esphome::ht16k33_char
