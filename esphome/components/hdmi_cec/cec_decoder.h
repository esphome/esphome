#pragma once

#include "hdmi_cec.h"

#include "esphome/core/progmem.h"

#if defined(USE_HDMI_CEC_DECODER) && defined(ESPHOME_LOG_HAS_DEBUG)

namespace esphome::hdmi_cec {

/// Writes a one-line text form of a CEC frame for the debug log, from the HDMI 1.4 CEC supplement
/// (vendor names and ARC opcodes as in v4l-utils, audio descriptors as in EDID).
class Decoder final {
 public:
  /// Appends to line from pos; size counts the whole line buffer
  Decoder(const Frame &frame, char *line, size_t size, size_t pos)
      : frame_(frame), line_(line), size_(size), pos_(pos) {}

  /// Decodes the frame and returns the new end of the line
  size_t decode();

  /// The kinds of operand the decoder prints; an opcode lists up to two of them
  enum Operand : uint8_t {
    OPERAND_NONE,
    OPERAND_UNDECODED,  // printed as [.], and decoding stops: its length is not known
    OPERAND_ABORT_REASON,
    OPERAND_AUDIO_FORMAT,  // repeats to the end of the frame, at most 4 times
    OPERAND_AUDIO_STATUS,
    OPERAND_CEC_VERSION,
    OPERAND_DEVICE_TYPE,
    OPERAND_DISPLAY_CONTROL,
    OPERAND_FEATURE_OPCODE,
    OPERAND_OPTIONAL_PHYSICAL_ADDRESS,  // Off when absent
    OPERAND_PHYSICAL_ADDRESS,
    OPERAND_POWER_STATUS,
    OPERAND_SHORT_AUDIO_DESCRIPTOR,  // repeats to the end of the frame
    OPERAND_SYSTEM_AUDIO_STATUS,
    OPERAND_TEXT,  // the rest of the frame
    OPERAND_UI_COMMAND,
    OPERAND_VENDOR_ID,
  };

 protected:
  /// Appends one operand; false when decoding stops
  bool decode_operand_(Operand operand);
  /// Appends one character without a bounds check: the line has room for the longest text
  void append_char_(char c);
  /// Appends "[name]" for a string in flash
  void append_name_(ProgmemStr name);
  void append_physical_address_();
  void append_short_audio_descriptor_();
  void append_text_();

  const Frame &frame_;
  char *const line_;
  const size_t size_;
  size_t pos_;
  size_t offset_{2};  // the next operand byte, after the header and the opcode
};

}  // namespace esphome::hdmi_cec

#endif
