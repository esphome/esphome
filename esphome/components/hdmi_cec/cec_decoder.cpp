#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <array>

#include "esphome/core/defines.h"
#include "esphome/core/log.h"

#ifdef USE_HDMI_CEC_DECODER
#include "hdmi_cec.h"
#include "cec_decoder.h"

namespace esphome::hdmi_cec {

const std::array<const char *, 0x77> Decoder::UI_COMMANDS = {/* 0x00 = */ "Select",
                                                             "Up",
                                                             "Down",
                                                             "Left",
                                                             "Right",
                                                             "Right-Up",
                                                             "Right-Down",
                                                             "Left-Up",
                                                             /* 0x08 = */ "Left-Down",
                                                             "Root Menu",
                                                             "Setup Menu",
                                                             "Contents Menu",
                                                             "Favorite Menu",
                                                             "Exit",
                                                             "Reserved",
                                                             "Reserved",
                                                             /* 0x10 = */ "Media Top Menu",
                                                             "Media Context-sensitive Menu",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             /* 0x18 = */ "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Number Entry Mode",
                                                             "11",
                                                             "12",
                                                             /* 0x20 = */ "0",
                                                             "1",
                                                             "2",
                                                             "3",
                                                             "4",
                                                             "5",
                                                             "6",
                                                             "7",
                                                             /* 0x28 = */ "8",
                                                             "9",
                                                             "Dot",
                                                             "Enter",
                                                             "Clear",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Next Favorite",
                                                             /* 0x30 = */ "Channel Up",
                                                             "Channel Down",
                                                             "Previous Channel",
                                                             "Sound Select",
                                                             "Input Select",
                                                             "Display Information",
                                                             "Help",
                                                             "Page Up",
                                                             /* 0x38 = */ "Page Down",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             /* 0x40 = */ "Power",
                                                             "Volume Up",
                                                             "Volume Down",
                                                             "Mute",
                                                             "Play",
                                                             "Stop",
                                                             "Pause",
                                                             "Record",
                                                             /* 0x48 = */ "Rewind",
                                                             "Fast forward",
                                                             "Eject",
                                                             "Forward",
                                                             "Backward",
                                                             "Stop-Record",
                                                             "Pause-Record",
                                                             "Reserved",
                                                             /* 0x50 = */ "Angle",
                                                             "Sub picture",
                                                             "Video on Demand",
                                                             "Electronic Program Guide",
                                                             "Timer Programming",
                                                             "Initial Configuration",
                                                             "Select Broadcast Type",
                                                             "Select Sound Presentation",
                                                             /* 0x58 = */ "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             "Reserved",
                                                             /* 0x60 = */ "Play Function",
                                                             "Pause-Play Function",
                                                             "Record Function",
                                                             "Pause-Record Function",
                                                             "Stop Function",
                                                             "Mute Function",
                                                             "Restore Volume Function",
                                                             "Tune Function",
                                                             /* 0x68 = */ "Select Media Function",
                                                             "Select A/V Input Function",
                                                             "Select Audio Input Function",
                                                             "Power Toggle Function",
                                                             "Power Off Function",
                                                             "Power On Function",
                                                             "Reserved",
                                                             "Reserved",
                                                             /* 0x70 = */ "Reserved",
                                                             "F1 (Blue)",
                                                             "F2 (Red)",
                                                             "F3 (Green)",
                                                             "F4 (Yellow)",
                                                             "F5",
                                                             "Data"};

// See 'short audio descriptor' in https://en.wikipedia.org/wiki/Extended_Display_Identification_Data
const std::array<const char *, 0x11> Decoder::AUDIO_FORMATS = {
    "reserved", "LPCM", "AC3",    "MPEG-1",           "MP3",       "MPEG-2",  "AAC",       "DTS", "ATRAC",
    "DSD",      "DD+",  "DTS-HD", "MAT/Dolby TrueHD", "DST Audio", "WMA Pro", "Extension?"};

const std::array<const char *, 8> Decoder::AUDIO_SAMPLERATES = {"32", "44.1", "48",  "88",
                                                                "96", "176",  "192", "Reserved"};

template<uint32_t OPERANDS> bool Decoder::do_operand_() {
  if (OPERANDS <= 0xFF) {
    // generic function called for single operand of unkown type and length
    return append_operand_(".");
  } else {
    // generic function to handle two or more operands
    return do_operand_<OPERANDS & 0xFF>() && do_operand_<(OPERANDS >> 8u)>();
  }
}

#define APPEND_LINE(...) (length_ = buf_append_printf(line_, size_, length_, __VA_ARGS__))

/**
 * List of specialised operand decode functions, one function per operand type.
 * (Not fully complete, might be extended later)
 */
template<> bool Decoder::do_operand_<Decoder::NONE>() { return false; }

template<> bool Decoder::do_operand_<Decoder::ABORT_REASON>() {
  const static std::array<const char *, 6> NAMES = {
      "Unrecognized opcode", "Not in correct mode to respond", "Cannot provide source", "Invalid operand", "Refused",
      "Unable to determine"};
  return append_operand_<NAMES.size()>(NAMES);
}

template<> bool Decoder::do_operand_<Decoder::AUDIO_FORMAT>() {
  // this type of operand comes in a sequence, until exhausted
  bool ok = true;
  while (ok && (offset_ < frame_.size())) {
    ok = append_operand_<AUDIO_FORMATS.size()>(AUDIO_FORMATS);
  }
  return ok;
}

template<> bool Decoder::do_operand_<Decoder::AUDIO_STATUS>() {
  char line[20];
  if (offset_ < frame_.size()) {
    uint8_t field = frame_.at(offset_);
    std::snprintf(line, sizeof(line), "Mute=%d,Vol=%02X", (field >> 7), (field & 0x7f));
    return append_operand_(line);
  } else {
    return append_operand_("?");
  }
}

template<> bool Decoder::do_operand_<Decoder::DEVICE_TYPE>() {
  const static std::array<const char *, 8> NAMES = {"TV",         "Recording Device", "Reserved",
                                                    "Tuner",      "Playback Device",  "Audio System",
                                                    "CEC Switch", "Video Processor"};
  return append_operand_<NAMES.size()>(NAMES);
}

template<> bool Decoder::do_operand_<Decoder::DISPLAY_CONTROL>() {
  const static std::array<const char *, 4> NAMES = {"Default time", "Until cleared", "Clear previous", "Reserved"};
  return append_operand_<NAMES.size()>(NAMES);
}

template<> bool Decoder::do_operand_<Decoder::FEATURE_OPCODE>() {
  if (offset_ >= frame_.size()) {
    return false;
  }
  uint8_t opcode = frame_.at(offset_);
  return append_operand_(find_opcode_name_(opcode));
}

template<> bool Decoder::do_operand_<Decoder::OSD_STRING>() {
  char line[20];  // frame size() is at most 16
  unsigned int i;
  for (i = 0; i < frame_.size() - offset_; i++) {
    line[i] = (char) (frame_.at(offset_ + i));
  }
  line[i] = '\0';           // append '\0' termination: that is likely NOT part of the frame
  offset_ = frame_.size();  // no useful data further in this frame
  return append_operand_(line);
}

template<> bool Decoder::do_operand_<Decoder::PHYSICAL_ADDRESS>() {
  // Exception: if this is an operand of <System Audio Mode Request> 0x70, then this operand is
  // merely optional, and its absence means 'Off'
  if (frame_.at(1) == 0x70 && offset_ >= frame_.size()) {
    return append_operand_("Off");
  }
  if (offset_ + 1 >= frame_.size()) {
    return append_operand_("?", 2);
  }
  char line[12];
  std::snprintf(line, sizeof(line), "%1x.%1x.%1x.%1x", (frame_.at(offset_) >> 4) & 0xF, frame_.at(offset_) & 0xF,
                (frame_.at(offset_ + 1) >> 4) & 0xF, frame_.at(offset_ + 1) & 0xF);
  return append_operand_(line, 2);
}

template<> bool Decoder::do_operand_<Decoder::POWER_STATUS>() {
  const static std::array<const char *, 4> NAMES = {"On", "Standby", "Standby->On", "On->Standby"};
  return append_operand_<NAMES.size()>(NAMES);
}

template<> bool Decoder::do_operand_<Decoder::SHORT_AUDIO_DESCRIPTOR>() {
  // The frame can have a sequence of these operands, count is not fixed;
  // each such operand takes 3 bytes in the frame.
  // For a specification of this "Short Audio descriptor" format, see the Wikipedia page on
  // "Extended Display Identification Data (EDID)", section "Audio Data Blocks".
  std::array<char, 100> line;
  uint32_t pos = 0;
  bool ok = true;
  while (ok && (offset_ + 2 < frame_.size())) {
    const uint8_t descriptor = frame_.at(offset_);
    uint8_t format = (descriptor >> 3) & 0x0F;
    pos = buf_append_printf(&line[0], line.size(), 0, "%s", AUDIO_FORMATS[format]);
    pos = buf_append_printf(&line[0], line.size(), pos, ",num_channels=%d", (descriptor & 0x07));
    uint8_t rates = frame_.at(offset_ + 1);
    for (int bit = 0; rates; bit++, rates >>= 1) {
      if (rates & 0x1) {
        // show support of various audio sample rates
        pos = buf_append_printf(&line[0], line.size(), pos, ",%skHz", AUDIO_SAMPLERATES[bit]);
      }
    }
    if (format == 1) {
      // for LPCM format
      uint8_t widths = frame_.at(offset_ + 2) & 0x7;
      for (int i = 0; widths; i++, widths >>= 1) {
        if (widths & 0x1) {
          // show support of audio samble bit widths of 16, 20, and/or 24
          pos = buf_append_printf(&line[0], line.size(), pos, ",%dbits", (16 + 4 * i));
        }
      }
    }
    ok = append_operand_(line.data(), 3);
  }
  // Note: Further descriptor 'extensions' not yet decoded
  return ok;
}

template<> bool Decoder::do_operand_<Decoder::SYSTEM_AUDIO_STATUS>() {
  const static std::array<const char *, 2> NAMES = {"Off", "On"};
  return append_operand_<NAMES.size()>(NAMES);
}

template<> bool Decoder::do_operand_<Decoder::UI_COMMAND>() {
  uint8_t command = frame_.at(offset_);
  bool ok = append_operand_<UI_COMMANDS.size()>(UI_COMMANDS);
  if (!ok) {
    return false;
  }
  // out of the 100+ UI commands, a few exceptional UI commands have appended an extra parameter:
  switch (command) {
    case 0x56:
      return do_operand_<UI_BROADCAST_TYPE>();
    case 0x57:
      return do_operand_<UI_SOUND_PRESENTATION_CONTROL>();
    case 0x60:
      return do_operand_<PLAY_MODE>();
    case 0x67:
      return do_operand_<CHANNEL_IDENTIFIER>();
    case 0x68:
      return do_operand_<UI_FUNCTION_MEDIA>();
    case 0x69:
      return do_operand_<UI_FUNCTION_SELECT_AV_INPUT>();
    case 0x6A:
      return do_operand_<UI_FUNCTION_SELECT_AUDIO_INPUT>();
    default:
      return ok;
  }
}

template<> bool Decoder::do_operand_<Decoder::VENDOR_ID>() {
  if (offset_ + 2 >= frame_.size()) {
    return append_operand_("?", 3);
  }
  uint32_t id =
      (uint32_t) (frame_.at(offset_)) << 16 | (uint32_t) (frame_.at(offset_ + 1)) << 8 | frame_.at(offset_ + 2);
  const char *const *name_lookup = VENDOR_IDS.find(id);
  const char *vendor_name = name_lookup ? (*name_lookup) : nullptr;
  if (!vendor_name) {
    // if the hdmi-cec vendor id is not in our list, the id value itself is printed.
    char line[12];
    std::snprintf(line, sizeof(line), "ID=%06lx", id);
    return append_operand_(line, 3);
  }
  return append_operand_(vendor_name, 3);
}

template<> bool Decoder::do_operand_<Decoder::CEC_VERSION>() {
  const static std::array<const char *, 9> NAMES = {"?", "1.2", "1.2a", "1.3", "1.3a", "1.4", "2.0", "2.x", "2.x"};
  return append_operand_<NAMES.size()>(NAMES);
}

const Decoder::CecOpcodeTable Decoder::CEC_OPCODE_TABLE = {
    {// Must be given sorted on increasing opcode:
     // opcode,   name,       function pointer with specification of its operands
     {OPCODE_FEATURE_ABORT, {"Feature Abort", &Decoder::do_operand_<two(FEATURE_OPCODE, ABORT_REASON)>}},
     {OPCODE_IMAGE_VIEW_ON, {"Image View On", &Decoder::do_operand_<NONE>}},
     {OPCODE_TUNER_STEP_INCREMENT, {"Tuner Step Increment", &Decoder::do_operand_<NONE>}},
     {OPCODE_TUNER_STEP_DECREMENT, {"Tuner Step Decrement", &Decoder::do_operand_<NONE>}},
     {OPCODE_TUNER_DEVICE_STATUS, {"Tuner Device Status", &Decoder::do_operand_<TUNER_DEVICE_INFO>}},
     {OPCODE_GIVE_TUNER_DEVICE_STATUS, {"Give Tuner Device Status", &Decoder::do_operand_<STATUS_REQUEST>}},
     {OPCODE_RECORD_ON, {"Record On", &Decoder::do_operand_<RECORD_SOURCE>}},
     {OPCODE_RECORD_STATUS, {"Record Status", &Decoder::do_operand_<RECORD_STATUS_INFO>}},
     {OPCODE_RECORD_OFF, {"Record Off", &Decoder::do_operand_<NONE>}},
     {OPCODE_TEXT_VIEW_ON, {"Text View On", &Decoder::do_operand_<NONE>}},
     {OPCODE_RECORD_TV_SCREEN, {"Record TV Screen", &Decoder::do_operand_<NONE>}},
     {OPCODE_GIVE_DECK_STATUS, {"Give Deck Status", &Decoder::do_operand_<STATUS_REQUEST>}},
     {OPCODE_DECK_STATUS, {"Deck Status", &Decoder::do_operand_<DECK_INFO>}},
     {OPCODE_SET_MENU_LANGUAGE, {"Set Menu Language", &Decoder::do_operand_<LANGUAGE>}},
     {OPCODE_CLEAR_ANALOG_TIMER, {"Clear Analogue Timer", &Decoder::do_operand_<two(START_DATE_TIME, DURATION)>}},
     {OPCODE_SET_ANALOG_TIMER, {"Set Analogue Timer", &Decoder::do_operand_<two(START_DATE_TIME, DURATION)>}},
     {OPCODE_TIMER_STATUS, {"Timer Status", &Decoder::do_operand_<TIMER_STATUS_DATA>}},
     {OPCODE_STANDBY, {"Standby", &Decoder::do_operand_<NONE>}},
     {OPCODE_PLAY, {"Play", &Decoder::do_operand_<PLAY_MODE>}},
     {OPCODE_DECK_CONTROL, {"Deck Control", &Decoder::do_operand_<DECK_CONTROL_MODE>}},
     {OPCODE_TIMER_CLEARED_STATUS, {"Timer Cleared Status", &Decoder::do_operand_<TIMER_CLEARED_STATUS_DATA>}},
     {OPCODE_USER_CONTROL_PRESSED, {"User Control Pressed", &Decoder::do_operand_<UI_COMMAND>}},
     {OPCODE_USER_CONTROL_RELEASED, {"User Control Released", &Decoder::do_operand_<NONE>}},
     {OPCODE_GIVE_OSD_NAME, {"Give OSD Name", &Decoder::do_operand_<NONE>}},
     {OPCODE_SET_OSD_NAME, {"Set OSD Name", &Decoder::do_operand_<OSD_NAME>}},
     {OPCODE_SET_OSD_STRING, {"Set OSD String", &Decoder::do_operand_<two(DISPLAY_CONTROL, OSD_STRING)>}},
     {OPCODE_SET_TIMER_PROGRAM_TITLE, {"Set Timer Program Title", &Decoder::do_operand_<PROGRAM_TITLE_STRING>}},
     {OPCODE_SYSTEM_AUDIO_MODE_REQUEST, {"System Audio Mode Request", &Decoder::do_operand_<PHYSICAL_ADDRESS>}},
     {OPCODE_GIVE_AUDIO_STATUS, {"Give Audio Status", &Decoder::do_operand_<NONE>}},
     {OPCODE_SET_SYSTEM_AUDIO_MODE, {"Set System Audio Mode", &Decoder::do_operand_<SYSTEM_AUDIO_STATUS>}},
     {OPCODE_REPORT_AUDIO_STATUS, {"Report Audio Status", &Decoder::do_operand_<AUDIO_STATUS>}},
     {OPCODE_GIVE_SYSTEM_AUDIO_MODE_STATUS, {"Give System Audio Mode Status", &Decoder::do_operand_<NONE>}},
     {OPCODE_SYSTEM_AUDIO_MODE_STATUS, {"System Audio Mode Status", &Decoder::do_operand_<SYSTEM_AUDIO_STATUS>}},
     {OPCODE_ROUTING_CHANGE, {"Routing Change", &Decoder::do_operand_<two(PHYSICAL_ADDRESS, PHYSICAL_ADDRESS)>}},
     {OPCODE_ROUTING_INFORMATION, {"Routing Information", &Decoder::do_operand_<PHYSICAL_ADDRESS>}},
     {OPCODE_ACTIVE_SOURCE, {"Active Source", &Decoder::do_operand_<PHYSICAL_ADDRESS>}},
     {OPCODE_GIVE_PHYSICAL_ADDRESS, {"Give Physical Address", &Decoder::do_operand_<NONE>}},
     {OPCODE_REPORT_PHYSICAL_ADDRESS,
      {"Report Physical Address", &Decoder::do_operand_<two(PHYSICAL_ADDRESS, DEVICE_TYPE)>}},
     {OPCODE_REQUEST_ACTIVE_SOURCE, {"Request Active Source", &Decoder::do_operand_<NONE>}},
     {OPCODE_SET_STREAM_PATH, {"Set Stream Path", &Decoder::do_operand_<PHYSICAL_ADDRESS>}},
     {OPCODE_DEVICE_VENDOR_ID, {"Device Vendor ID", &Decoder::do_operand_<VENDOR_ID>}},
     {OPCODE_VENDOR_COMMAND, {"Vendor Command", &Decoder::do_operand_<VENDOR_SPECIFIC_DATA>}},
     {OPCODE_VENDOR_REMOTE_BUTTON_DOWN, {"Vendor Remote Button Down", &Decoder::do_operand_<VENDOR_SPECIFIC_RC_CODE>}},
     {OPCODE_VENDOR_REMOTE_BUTTON_UP, {"Vendor Remote Button Up", &Decoder::do_operand_<NONE>}},
     {OPCODE_GIVE_DEVICE_VENDOR_ID, {"Give Device Vendor ID", &Decoder::do_operand_<NONE>}},
     {OPCODE_MENU_REQUEST, {"Menu Request", &Decoder::do_operand_<MENU_REQUEST_TYPE>}},
     {OPCODE_MENU_STATUS, {"Menu Status", &Decoder::do_operand_<MENU_STATE>}},
     {OPCODE_GIVE_DEVICE_POWER_STATUS, {"Give Device Power Status", &Decoder::do_operand_<NONE>}},
     {OPCODE_REPORT_POWER_STATUS, {"Report Power Status", &Decoder::do_operand_<POWER_STATUS>}},
     {OPCODE_GET_MENU_LANGUAGE, {"Get Menu Language", &Decoder::do_operand_<NONE>}},
     {OPCODE_SELECT_ANALOGUE_SERVICE,
      {"Select Analogue Service",
       &Decoder::do_operand_<three(ANALOG_BROADCAST_TYPE, ANALOG_FREQUENCY, BROADCAST_SYSTEM)>}},
     {OPCODE_SELECT_DIGITAL_SERVICE, {"Select Digital Service", &Decoder::do_operand_<DIGITAL_SERVICE_IDENTIFICATION>}},
     {OPCODE_SET_AUDIO_RATE, {"Set Audio Rate", &Decoder::do_operand_<AUDIO_RATE>}},
     {OPCODE_INACTIVE_SOURCE, {"Inactive Source", &Decoder::do_operand_<PHYSICAL_ADDRESS>}},
     {OPCODE_SET_DIGITAL_TIMER, {"Set Digital Timer", &Decoder::do_operand_<two(START_DATE_TIME, DURATION)>}},
     {OPCODE_CLEAR_DIGITAL_TIMER, {"Clear Digital Timer", &Decoder::do_operand_<two(START_DATE_TIME, DURATION)>}},
     {OPCODE_CEC_VERSION, {"CEC Version", &Decoder::do_operand_<CEC_VERSION>}},
     {OPCODE_GET_CEC_VERSION, {"Get CEC Version", &Decoder::do_operand_<NONE>}},
     {OPCODE_VENDOR_COMMAND_WITH_ID,
      {"Vendor Command With ID", &Decoder::do_operand_<two(VENDOR_ID, VENDOR_SPECIFIC_DATA)>}},
     {OPCODE_CLEAR_EXTERNAL_TIMER, {"Clear External Timer", &Decoder::do_operand_<two(START_DATE_TIME, DURATION)>}},
     {OPCODE_SET_EXTERNAL_TIMER, {"Set External Timer", &Decoder::do_operand_<two(START_DATE_TIME, DURATION)>}},
     {OPCODE_REPORT_SHORT_AUDIO_DESCRIPTOR,
      {"Report Short Audio Descriptor", &Decoder::do_operand_<SHORT_AUDIO_DESCRIPTOR>}},
     {OPCODE_REQUEST_SHORT_AUDIO_DESCRIPTOR, {"Request Short Audio Descriptor", &Decoder::do_operand_<AUDIO_FORMAT>}},
     {OPCODE_INITIATE_ARC, {"Initiate ARC", &Decoder::do_operand_<NONE>}},
     {OPCODE_REPORT_ARC_INITIATED, {"Report ARC Initiated", &Decoder::do_operand_<NONE>}},
     {OPCODE_REPORT_ARC_TERMINATED, {"Report ARC Terminated", &Decoder::do_operand_<NONE>}},
     {OPCODE_REQUEST_ARC_INITIATION, {"Request ARC Initiation", &Decoder::do_operand_<NONE>}},
     {OPCODE_REQUEST_ARC_TERMINATION, {"Request ARC Termination", &Decoder::do_operand_<NONE>}},
     {OPCODE_TERMINATE_ARC, {"Terminate ARC", &Decoder::do_operand_<NONE>}},
     {OPCODE_CDC_MESSAGE, {"CDC Message", &Decoder::do_operand_<NONE>}},
     {OPCODE_ABORT, {"Abort", &Decoder::do_operand_<NONE>}}}};

const Decoder::VendorIdTable Decoder::VENDOR_IDS = {
    {// Must be given sorted on increasing id:
     {0x000039, "Toshiba"}, {0x0000F0, "Samsung"},     {0x0005CD, "Denon"},         {0x000678, "Maranz"},
     {0x000982, "Loewe"},   {0x0009B0, "Onkyo"},       {0x000CB8, "Medion"},        {0x000CE7, "Toshiba"},
     {0x0010FA, "Apple"},   {0x001582, "Pulse Eight"}, {0x001950, "Harman Kardon"}, {0x001A11, "Google"},
     {0x0020C7, "Akai"},    {0x002467, "AOC"},         {0x008045, "Panasonic"},     {0x00903E, "Philips"},
     {0x009053, "Daewoo"},  {0x00A0DE, "Yamaha"},      {0x00D0D5, "Grundig"},       {0x00E036, "Pioneer"},
     {0x00E091, "LG"},      {0x08001F, "Sharp"},       {0x080046, "Sony"},          {0x18C086, "Broadcom"},
     {0x534850, "Sharp"},   {0x6B746D, "Vizio"},       {0x8065E9, "Benq"},          {0x9C645E, "Harman Kardon"}}};

void Decoder::address_decode_() {
  const static std::array<const char *, 16> NAMES = {"TV",           "RecordingDev1", "RecordingDev2", "Tuner1",
                                                     "PlaybackDev1", "AudioSystem",   "Tuner2",        "Tuner3",
                                                     "PlaybackDev2", "RecordingDev3", "Tuner4",        "PlaybackDev3",
                                                     "Reserved",     "Reserved",      "SpecificUse",   "Unregistered"};
  const char *dst = (frame_.is_broadcast()) ? "All" : NAMES[frame_.destination_addr()];
  const char *src = NAMES[frame_.initiator_addr()];
  APPEND_LINE("%s to %s: ", src, dst);
}

const char *Decoder::find_opcode_name_(uint32_t opcode) const {
  const FrameType *frametype = CEC_OPCODE_TABLE.find(opcode);

  if (!frametype)
    return "?";

  return frametype->name_;
}

/**
 * Helper function to implement the 'do_operand' methods, to gather a textual representation.
 * @return true if a further operand can be decoded, false otherwise
 */
bool Decoder::append_operand_(const char *word, uint8_t offset_incr /* default 1 */) {
  APPEND_LINE("[%s]", word);
  offset_ += offset_incr;
  return (length_ < size_) && (offset_ < frame_.size());
}

/**
 * Entry function 'decode' to call for full decode of a CEC frame
 */
int Decoder::decode() {
  // prepare text buffer state variables for an empty line
  length_ = 0;            // currently accumulated length of text of operands
  line_[length_] = '\0';  // initialise output text to empty string

  if (!line_ || !size_)
    return 0;

  // print src and dest fields into 'line_'
  address_decode_();

  // print opcode field
  const FrameType *frametype = nullptr;
  if (frame_.size() <= 1) {
    // Missing frame operation field?
    APPEND_LINE("Ping");
  } else {
    // find operation name
    frametype = CEC_OPCODE_TABLE.find(frame_.opcode());
    const char *opname = frametype ? frametype->name_ : "?";
    APPEND_LINE("<%s>", opname);
  }

  // convert operand fields to text:
  if (frametype) {
    offset_ = 2;  // location in frame of first operand, after address-byte and opcode-byte
    OperandDecode_f f = frametype->decode_f_;
    (this->*f)();  // call one of the above 'do_operand_<xx>' methods
  }
  return length_;
}

}  // namespace esphome::hdmi_cec
#endif  // USE_HDMI_CEC_DECODER
