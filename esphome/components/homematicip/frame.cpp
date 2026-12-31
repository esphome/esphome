#include "frame.h"

#include <algorithm>

#include "esphome/components/aes_ccm/aes_ccm.h"

namespace esphome::homematicip {

// First header byte
static constexpr uint8_t SECURITY_4_BYTE_MIC = 0x10;
static constexpr uint8_t FRAGMENTED_OR_CYCLIC = 0xC0;
// Third: protocol version 8, up to 7 hops
static constexpr uint8_t VERSION_AND_HOPS = 0x8E;

static constexpr uint8_t SCRAMBLE_START = 0x76;
static constexpr uint8_t SCRAMBLE_OFFSET = 0xDC;

// Each byte is mixed with the scrambled byte before it, except for the last one, which is mixed with the second plain
// byte. The scrambled bytes are the input when decoding and the output when encoding.
static void scramble(const uint8_t *in, uint8_t *out, size_t size, bool decode) {
  const uint8_t *scrambled = decode ? in : out;
  const uint8_t *plain = decode ? out : in;
  const size_t last = size - 1;
  out[0] = in[0] ^ SCRAMBLE_START;
  for (size_t i = 1; i < last; i++)
    out[i] = in[i] ^ static_cast<uint8_t>(scrambled[i - 1] + SCRAMBLE_OFFSET);
  out[last] = in[last] ^ plain[1];
}

std::array<uint8_t, MIC_SIZE> encrypt(const Key &key, std::span<const uint8_t, std::tuple_size_v<Nonce>> nonce,
                                      std::span<uint8_t> data) {
  std::array<uint8_t, MIC_SIZE> mic;
  // Cannot fail, as it only refuses other sizes of the nonce and the integrity code
  aes_ccm::encrypt_and_tag(key.data(), nonce.data(), nonce.size(), nullptr, 0, data.data(), data.size(), data.data(),
                           mic.data(), mic.size());
  return mic;
}

Frame::Frame(uint8_t control, uint32_t source, uint32_t destination, uint32_t router,
             std::span<const uint8_t> payload) {
  this->data_[0] = control;
  this->data_[1] = router != 0 ? FLAG_ROUTED : uint8_t{0};
  this->data_[2] = VERSION_AND_HOPS;
  const size_t offset = this->header_size_();
  if (payload.empty() || payload.size() > MAX_SIZE - offset)  // A frame without a payload is not received
    return;
  this->size_ = offset + payload.size();
  put_be24(put_be24(&this->data_[3], source), router != 0 ? router : destination);
  if (router != 0)
    put_be24(&this->data_[offset - ADDRESS_SIZE], destination);
  std::ranges::copy(payload, &this->data_[offset]);
}

Frame Frame::acknowledgement(const Frame &frame) {
  Frame result;
  put_be24(put_be24(result.data_.data(), frame.source()), frame.destination());
  result.size_ = ACKNOWLEDGEMENT_SIZE;
  return result;
}

Frame Frame::encrypted(uint32_t source, uint32_t destination, Content content, std::span<const uint8_t> payload,
                       uint32_t counter, const Key &network_key, uint32_t router) {
  Frame frame(SECURITY_4_BYTE_MIC | static_cast<uint8_t>(content), source, destination, router, payload);
  if (frame.size_ == 0)
    return frame;
  put_be32(&frame.data_[COUNTER_OFFSET], counter);
  const auto data = std::span(frame.data_).first(frame.size_).subspan(SECURED_HEADER_SIZE);
  std::ranges::copy(encrypt(network_key, std::span(frame.data_).first<MIC_OFFSET>(), data), &frame.data_[MIC_OFFSET]);
  return frame;
}

bool Frame::decode(std::span<const uint8_t> packet) {
  if (packet.size() < ACKNOWLEDGEMENT_SIZE || packet.size() > MAX_SIZE)
    return false;
  this->size_ = packet.size();
  scramble(packet.data(), this->data_.data(), packet.size(), true);

  if (this->is_acknowledgement())
    return true;
  const uint8_t security = this->data_[0] & SECURITY_MASK;
  if ((this->data_[0] & FRAGMENTED_OR_CYCLIC) != 0 ||
      ((this->data_[1] & ROUTING_MASK) != 0 && !this->is_forwarded_()) ||
      (security != 0 && security != SECURITY_4_BYTE_MIC))
    return false;
  return this->size_ > this->header_size_();
}

std::span<const uint8_t> Frame::encode(std::span<uint8_t, MAX_SIZE> buffer) const {
  if (this->size_ == 0)
    return {};
  scramble(this->data_.data(), buffer.data(), this->size_, false);
  return buffer.first(this->size_);
}

bool Frame::decrypt(const Key &network_key) {
  if (!this->is_encrypted() || this->size_ <= SECURED_HEADER_SIZE)
    return false;
  // The nonce is the header and the counter. Whether the frame acknowledges another one is not protected.
  Nonce nonce;
  std::copy_n(this->data_.begin(), nonce.size(), nonce.begin());
  nonce[1] &= ~FLAG_ACKNOWLEDGES;
  uint8_t *payload = &this->data_[SECURED_HEADER_SIZE];
  return aes_ccm::auth_decrypt(network_key.data(), nonce.data(), nonce.size(), nullptr, 0, payload,
                               this->size_ - SECURED_HEADER_SIZE, payload, &this->data_[MIC_OFFSET], MIC_SIZE);
}

std::span<const uint8_t> Frame::payload() const {
  const size_t offset = this->header_size_();
  return std::span(this->data_).first(std::max<size_t>(this->size_, offset)).subspan(offset);
}

}  // namespace esphome::homematicip
