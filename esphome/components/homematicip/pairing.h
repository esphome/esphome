#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>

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
  std::span<const uint8_t, 12> sgtin;
  uint32_t type;  // Which model it is
  std::span<const uint8_t, 4> nonce;
  std::span<const uint8_t, 8> key_part;

  /// Empty if the frame is something else.
  static optional<PairingRequest> parse(const Frame &frame);
};

using PairingAccept = std::array<uint8_t, 45>;
/// The reply to a request, which only the device with that label can read. From then on, the device has that address,
/// and its frames count from that counter. The random bytes become a nonce and one half of a key, so they
/// must be new each time.
PairingAccept make_pairing_accept(const Label &label, const PairingRequest &request, const Key &network_key,
                                  uint32_t address, uint32_t counter, std::span<const uint8_t, 12> random);

/// The device took over the network key. Only for a frame that decrypt() accepted.
bool confirms_pairing(const Frame &frame);

}  // namespace esphome::homematicip
