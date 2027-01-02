#include "pairing.h"

#include <cstring>

#include "esphome/components/aes_ccm/aes_ccm.h"
#include "esphome/core/helpers.h"

namespace esphome::homematicip {

// The first payload byte of network management frames
static constexpr uint8_t PAIRING_REQUEST = 0x10;
static constexpr uint8_t PAIRING_CONFIRMATION = 0x30;
static constexpr uint8_t READY_TO_UNPAIR = 0xF1;

// Where the parts of a request start
static constexpr size_t REQUEST_SGTIN = 1;
static constexpr size_t REQUEST_TYPE = 15;
#ifdef USE_HOMEMATICIP_CUSTOM
static constexpr size_t REQUEST_VERSION = 19;
static constexpr size_t REQUEST_MODE = 22;
#endif
static constexpr size_t REQUEST_NONCE = 24;
static constexpr size_t REQUEST_KEY_PART = 32;
static constexpr size_t REQUEST_SIZE = 40;
// And of an accept
static constexpr size_t ACCEPT_NONCE = 2;
static constexpr size_t ACCEPT_INNER_MIC = 6;
static constexpr size_t ACCEPT_OWN_PART = 10;
static constexpr size_t ACCEPT_KEY = 18;
static constexpr size_t ACCEPT_ADDRESS = 34;
static constexpr size_t ACCEPT_OUTER_MIC = 41;
static_assert(ACCEPT_OUTER_MIC + MIC_SIZE == std::tuple_size_v<PairingAccept>);

optional<Label> Label::parse(const std::string &code) {
  // 4 characters, "SG", 24 hexadecimal digits, "DLK", 32 hexadecimal digits
  Label label;
  if (code.size() < 65 || memcmp(&code[4], "SG", 2) != 0 || memcmp(&code[30], "DLK", 3) != 0 ||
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
  return PairingRequest{.sgtin = payload.subspan<REQUEST_SGTIN, std::tuple_size_v<Sgtin>>(),
                        .type = encode_value<uint32_t>(&payload[REQUEST_TYPE]),
#ifdef USE_HOMEMATICIP_CUSTOM
                        .version = payload.subspan<REQUEST_VERSION, 3>(),
                        .mode = payload.subspan<REQUEST_MODE, 2>(),
#endif
                        .nonce = payload.subspan<REQUEST_NONCE, 4>(),
                        .key_part = payload.subspan<REQUEST_KEY_PART, 8>()};
}

static Nonce pairing_nonce(const Sgtin &sgtin, std::span<const uint8_t, 4> value) {
  Nonce nonce;
  memcpy(&nonce[0], &sgtin[3], 9);
  memcpy(&nonce[9], value.data(), 4);
  return nonce;
}

// Each side made up one half
static Key make_one_time_key(const PairingRequest &request, std::span<const uint8_t, 8> accept_part) {
  Key key;
  memcpy(&key[0], request.key_part.data(), 8);
  memcpy(&key[8], accept_part.data(), 8);
  return key;
}

PairingAccept make_pairing_accept(const Label &label, const PairingRequest &request, const Key &network_key,
                                  uint32_t address, uint32_t counter, std::span<const uint8_t, 12> random) {
  // From byte 2: nonce, inner integrity code, own part of the one-time key, network key, address, counter, outer code
  PairingAccept accept;  // Filled below, as an initial value would take up RAM on the ESP8266
  accept[0] = PAIRING_ACCEPT;
  accept[1] = VIA_LABEL_KEY;
  const auto nonce = std::span(accept).subspan<ACCEPT_NONCE, 4>();
  const auto own_part = std::span(accept).subspan<ACCEPT_OWN_PART, 8>();
  const auto key = std::span(accept).subspan<ACCEPT_KEY, 16>();
  memcpy(nonce.data(), random.data(), 4);
  memcpy(own_part.data(), &random[4], 8);
  memcpy(key.data(), network_key.data(), 16);
  // The network key is encrypted with a one-time key, and then with the label's
  const Key one_time_key = make_one_time_key(request, own_part);
  memcpy(&accept[ACCEPT_INNER_MIC], encrypt(one_time_key, pairing_nonce(label.sgtin, request.nonce), key).data(),
         MIC_SIZE);
  put_be32(put_be24(&accept[ACCEPT_ADDRESS], address), counter);
  memcpy(&accept[ACCEPT_OUTER_MIC], encrypt(label.key, pairing_nonce(label.sgtin, nonce), key).data(), MIC_SIZE);
  return accept;
}

optional<Membership> read_pairing_accept(const Label &label, const PairingRequest &request,
                                         std::span<const uint8_t> accept) {
  if (accept.size() != std::tuple_size_v<PairingAccept>)
    return {};
  const Key one_time_key = make_one_time_key(request, accept.subspan<ACCEPT_OWN_PART, 8>());
  const Nonce outer = pairing_nonce(label.sgtin, accept.subspan<ACCEPT_NONCE, 4>());
  const Nonce inner = pairing_nonce(label.sgtin, request.nonce);
  Membership result{
      .network_key = {},
      .address = encode_uint24(accept[ACCEPT_ADDRESS], accept[ACCEPT_ADDRESS + 1], accept[ACCEPT_ADDRESS + 2])};
  Key &key = result.network_key;
  if (!aes_ccm::auth_decrypt(label.key.data(), outer.data(), outer.size(), nullptr, 0, &accept[ACCEPT_KEY], key.size(),
                             key.data(), &accept[ACCEPT_OUTER_MIC], MIC_SIZE) ||
      !aes_ccm::auth_decrypt(one_time_key.data(), inner.data(), inner.size(), nullptr, 0, key.data(), key.size(),
                             key.data(), &accept[ACCEPT_INNER_MIC], MIC_SIZE))
    return {};
  return result;
}

bool confirms_pairing(const Frame &frame) {
  return frame.content() == Content::CONTENT_NETWORK_MANAGEMENT && frame.payload()[0] == PAIRING_CONFIRMATION;
}

bool is_ready_to_unpair(const Frame &frame) {
  return frame.content() == Content::CONTENT_NETWORK_MANAGEMENT && frame.payload()[0] == READY_TO_UNPAIR;
}

}  // namespace esphome::homematicip
