#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>

#include "esphome/core/defines.h"
#include "esphome/core/optional.h"
#include "frame.h"

namespace esphome::homematicip {

using Sgtin = std::array<uint8_t, 12>;  // The unique number of a device

/// What the QR code on a device contains
struct Label {
  Sgtin sgtin;
  Key key;

  /// Empty if this is not the text of such a code.
  static optional<Label> parse(const std::string &code);
};

/// A device asks for the network key. The spans point into the frame.
struct PairingRequest {
  std::span<const uint8_t, std::tuple_size_v<Sgtin>> sgtin;
  uint32_t type;  // Which model it is
#ifdef USE_HOMEMATICIP_CUSTOM
  std::span<const uint8_t, 3> version;  // Of the firmware
  std::span<const uint8_t, 2> mode;     // How it can be reached
#endif
  std::span<const uint8_t, 4> nonce;     // The last 4 bytes of a Nonce
  std::span<const uint8_t, 8> key_part;  // The first half of a key that is used once

  /// Empty if the frame is something else.
  static optional<PairingRequest> parse(const Frame &frame);
#ifdef USE_HOMEMATICIP_CUSTOM
  /// Others run on a battery and only hear what is sent right after their own messages, or wake up now and then.
  bool is_always_listening() const { return (this->mode[0] & 0x0F) == 0; }
#endif
};

// How the payload of the reply starts
static constexpr uint8_t PAIRING_ACCEPT = 0x20;
static constexpr uint8_t VIA_LABEL_KEY = 2;  // Which key protects the network key

using PairingAccept = std::array<uint8_t, 45>;
/// The payload of the reply to a request. Whoever knows the key on the label can read it, even later from a recording.
/// From then on, the device has that address, and its frames count from that counter, which must be higher than any
/// that it used with this network key before. The random bytes become a nonce and one half of a key, so they must be
/// new each time.
PairingAccept make_pairing_accept(const Label &label, const PairingRequest &request, const Key &network_key,
                                  uint32_t address, uint32_t counter, std::span<const uint8_t, 12> random);

/// What a device learns from the reply to its request
struct Membership {
  Key network_key;
  uint32_t address;  // Its new one
};
/// Only for a PAIRING_ACCEPT with VIA_LABEL_KEY. Reads it as the device does. Empty if it is for another device or
/// request.
optional<Membership> read_pairing_accept(const Label &label, const PairingRequest &request,
                                         std::span<const uint8_t> accept);

/// The device took over the network key. Only for a frame that decrypt() accepted.
bool confirms_pairing(const Frame &frame);

// Both are sent one after the other to unpair a device. In between, it replies that it is ready.
static constexpr uint8_t UNPAIRING_REQUEST = 0xF0;
static constexpr uint8_t UNPAIRING_CONFIRMATION = 0xF2;
/// Only for a frame that decrypt() accepted.
bool is_ready_to_unpair(const Frame &frame);

}  // namespace esphome::homematicip
