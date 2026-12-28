#include "pairing.h"

#include <algorithm>

#include "esphome/core/helpers.h"

namespace esphome::homematicip {

// The first payload byte of network management frames
static constexpr uint8_t PAIRING_REQUEST = 0x10;
static constexpr uint8_t PAIRING_ACCEPT = 0x20;
static constexpr uint8_t PAIRING_CONFIRMATION = 0x30;
static constexpr uint8_t VIA_LABEL_KEY = 2;  // The second one of an accept: which key protects the network key

// Where the parts of a request start
static constexpr size_t REQUEST_SGTIN = 1;
static constexpr size_t REQUEST_TYPE = 15;
static constexpr size_t REQUEST_NONCE = 24;
static constexpr size_t REQUEST_KEY_PART = 32;
static constexpr size_t REQUEST_SIZE = 40;

optional<Label> Label::parse(const std::string &code) {
  // 4 characters, "SG", 24 hexadecimal digits, "DLK", 32 hexadecimal digits
  Label label;
  if (code.size() < 65 || code.compare(4, 2, "SG") != 0 || code.compare(30, 3, "DLK") != 0 ||
      parse_hex(&code[6], 24, label.sgtin.data(), label.sgtin.size()) != 24 ||
      parse_hex(&code[33], 32, label.key.data(), label.key.size()) != 32)
    return {};
  return label;
}

optional<PairingRequest> PairingRequest::parse(const Frame &frame) {
  const auto payload = frame.payload();
  if (frame.is_encrypted() || frame.content() != Content::CONTENT_NETWORK_MANAGEMENT || payload.size() < REQUEST_SIZE ||
      payload[0] != PAIRING_REQUEST)
    return {};
  return PairingRequest{.sgtin = payload.subspan<REQUEST_SGTIN, 12>(),
                        .type = encode_value<uint32_t>(&payload[REQUEST_TYPE]),
                        .nonce = payload.subspan<REQUEST_NONCE, 4>(),
                        .key_part = payload.subspan<REQUEST_KEY_PART, 8>()};
}

static Nonce pairing_nonce(const Sgtin &sgtin, std::span<const uint8_t, 4> value) {
  Nonce nonce;
  std::copy(value.begin(), value.end(), std::copy(sgtin.begin() + 3, sgtin.end(), nonce.begin()));
  return nonce;
}

PairingAccept make_pairing_accept(const Label &label, const PairingRequest &request, const Key &network_key,
                                  uint32_t address, uint32_t counter, std::span<const uint8_t, 12> random) {
  // From byte 2: nonce, inner integrity code, own part of the one-time key, network key, address, counter, outer code
  PairingAccept accept{PAIRING_ACCEPT, VIA_LABEL_KEY};
  const auto nonce = std::span(accept).subspan<2, 4>();
  const auto own_part = std::span(accept).subspan<10, 8>();
  const auto key = std::span(accept).subspan<18, 16>();
  std::ranges::copy(random.first<4>(), nonce.begin());
  std::ranges::copy(random.last<8>(), own_part.begin());
  std::ranges::copy(network_key, key.begin());
  // The network key is encrypted with a one-time key, of which each side made up one half, and then with the label's
  Key one_time_key;
  std::ranges::copy(own_part, std::ranges::copy(request.key_part, one_time_key.begin()).out);
  std::ranges::copy(encrypt(one_time_key, pairing_nonce(label.sgtin, request.nonce), key), &accept[6]);
  put_be32(put_be24(&accept[34], address), counter);
  std::ranges::copy(encrypt(label.key, pairing_nonce(label.sgtin, nonce), key), &accept[41]);
  return accept;
}

bool confirms_pairing(const Frame &frame) {
  return frame.content() == Content::CONTENT_NETWORK_MANAGEMENT && frame.payload()[0] == PAIRING_CONFIRMATION;
}

}  // namespace esphome::homematicip
