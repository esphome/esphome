#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

// The parts of the HCI USB transport that need no hardware.
namespace esphome::usb_bluetooth {

static constexpr uint8_t HCI_EVENT_COMMAND_COMPLETE = 0x0E;
static constexpr uint8_t HCI_EVENT_COMMAND_STATUS = 0x0F;
// An event is code, parameter length and up to 255 parameter bytes
static constexpr size_t HCI_EVENT_MAX = 2 + 255;
// Bluetooth SIG company identifier, as reported in the local version
static constexpr uint16_t HCI_MANUFACTURER_REALTEK = 93;

/// The return parameters of Read Local Version Information.
struct HciVersion {
  uint8_t hci_version;
  uint16_t hci_revision;
  uint16_t manufacturer;
  uint16_t lmp_subversion;
};

static constexpr size_t HCI_VERSION_LENGTH = 8;

/// False when the parameters are shorter than HCI_VERSION_LENGTH.
inline bool parse_local_version(const uint8_t *params, size_t len, HciVersion &version) {
  if (len < HCI_VERSION_LENGTH)
    return false;
  // HCI version, HCI revision, LMP version, manufacturer, LMP subversion; little endian
  version = {params[0], static_cast<uint16_t>(params[1] | (params[2] << 8)),
             static_cast<uint16_t>(params[4] | (params[5] << 8)), static_cast<uint16_t>(params[6] | (params[7] << 8))};
  return true;
}

/// Puts HCI events back together from the packets of the interrupt IN endpoint. Where an event
/// ends follows from its length field: one that is a whole number of packets long ends without
/// a short packet.
class HciEventAssembler {
 public:
  enum class Result : uint8_t { RESULT_INCOMPLETE, RESULT_COMPLETE, RESULT_BROKEN };

  /// Add one packet of an endpoint with this maximum packet size. data() and size() describe the
  /// event after RESULT_COMPLETE or RESULT_BROKEN, until the next call.
  Result add(const uint8_t *packet, size_t len, size_t mps) {
    const size_t take = std::min(len, HCI_EVENT_MAX - this->len_);
    if (take != 0)
      memcpy(this->event_ + this->len_, packet, take);
    this->len_ += take;
    if (this->len_ >= 2 && this->len_ >= 2u + this->event_[1]) {
      this->size_ = 2u + this->event_[1];
      this->len_ = 0;
      return Result::RESULT_COMPLETE;
    }
    // Each event starts a transfer, so a short packet ends it: drop a broken one and start over
    if (this->len_ != 0 && len < mps) {
      this->size_ = this->len_;
      this->len_ = 0;
      return Result::RESULT_BROKEN;
    }
    return Result::RESULT_INCOMPLETE;
  }
  void reset() { this->len_ = 0; }
  const uint8_t *data() const { return this->event_; }
  size_t size() const { return this->size_; }

 protected:
  uint8_t event_[HCI_EVENT_MAX]{};
  size_t len_{0};
  size_t size_{0};
};

/// How many commands the controller takes after this event: Num_HCI_Command_Packets of a Command
/// Complete (also one for opcode 0, which only carries this number) or of a Command Status. False for
/// other events, which leave the number as it was.
inline bool parse_command_credits(const uint8_t *event, size_t len, uint8_t &credits) {
  // Command Complete: code, length, number of packets
  if (len >= 3 && event[0] == HCI_EVENT_COMMAND_COMPLETE) {
    credits = event[2];
    return true;
  }
  // Command Status: code, length, status, number of packets
  if (len >= 4 && event[0] == HCI_EVENT_COMMAND_STATUS) {
    credits = event[3];
    return true;
  }
  return false;
}

/// The controller's answer to a command.
struct HciCommandAnswer {
  uint8_t status;
  /// The return parameters after the status; empty for a Command Status event
  const uint8_t *params;
  size_t params_len;
};

/// Whether an event answers the command with this opcode: its Command Complete, or a Command
/// Status that refuses it. A Command Status without an error only says the command is running.
inline bool parse_command_answer(const uint8_t *event, size_t len, uint16_t opcode, HciCommandAnswer &answer) {
  if (opcode == 0 || len < 6)
    return false;
  // Command Complete: code, length, number of packets, opcode, status, return parameters
  if (event[0] == HCI_EVENT_COMMAND_COMPLETE && (event[3] | (event[4] << 8)) == opcode) {
    answer = {event[5], event + 6, len - 6};
    return true;
  }
  // Command Status: code, length, status, number of packets, opcode
  if (event[0] == HCI_EVENT_COMMAND_STATUS && event[2] != 0 && (event[4] | (event[5] << 8)) == opcode) {
    answer = {event[2], event + 6, 0};
    return true;
  }
  return false;
}

}  // namespace esphome::usb_bluetooth
