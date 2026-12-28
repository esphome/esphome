#include "frame.h"

#include <algorithm>

#include "esphome/components/aes_ccm/aes_ccm.h"

namespace esphome::homematicip {

// First header byte
static constexpr uint8_t SECURITY_4_BYTE_MIC = 0x10;
static constexpr uint8_t FRAGMENTED_OR_CYCLIC = 0xC0;
// Second
static constexpr uint8_t ROUTED_MASK = 0x78;
// Third: protocol version 8, up to 7 hops
static constexpr uint8_t VERSION_AND_HOPS = 0x8E;

static constexpr uint8_t SCRAMBLE_START = 0x76;
static constexpr uint8_t SCRAMBLE_OFFSET = 0xDC;

std::array<uint8_t, MIC_SIZE> encrypt(const Key &key, const Nonce &nonce, std::span<uint8_t> data) {
  std::array<uint8_t, MIC_SIZE> mic;
  // Cannot fail, as it only refuses other sizes of the nonce and the integrity code
  aes_ccm::encrypt_and_tag(key.data(), nonce.data(), nonce.size(), nullptr, 0, data.data(), data.size(), data.data(),
                           mic.data(), mic.size());
  return mic;
}

Frame::Frame(uint8_t control, uint32_t source, uint32_t destination, size_t offset, std::span<const uint8_t> payload) {
  if (payload.size() > MAX_SIZE - offset)
    return;
  this->data_ = {control, 0, VERSION_AND_HOPS};
  this->size_ = offset + payload.size();
  put_be24(put_be24(&this->data_[3], source), destination);
  std::ranges::copy(payload, &this->data_[offset]);
}

Frame Frame::acknowledgement(const Frame &frame) {
  Frame result;
  put_be24(put_be24(result.data_.data(), frame.source()), frame.destination());
  result.size_ = ACKNOWLEDGEMENT_SIZE;
  return result;
}

Frame Frame::encrypted(uint32_t source, uint32_t destination, Content content, std::span<const uint8_t> payload,
                       uint32_t counter, const Key &network_key) {
  Frame frame(SECURITY_4_BYTE_MIC | static_cast<uint8_t>(content), source, destination, SECURED_HEADER_SIZE, payload);
  if (frame.size_ == 0)
    return frame;
  put_be32(&frame.data_[COUNTER_OFFSET], counter);
  const auto data = std::span(frame.data_).first(frame.size_).subspan(SECURED_HEADER_SIZE);
  std::ranges::copy(encrypt(network_key, frame.nonce_(), data), &frame.data_[MIC_OFFSET]);
  return frame;
}

bool Frame::decode(std::span<const uint8_t> packet) {
  if (packet.size() < ACKNOWLEDGEMENT_SIZE || packet.size() > MAX_SIZE)
    return false;
  this->size_ = packet.size();

  // Each byte is mixed with the scrambled byte before it, except for the last one
  const size_t last = packet.size() - 1;
  this->data_[0] = packet[0] ^ SCRAMBLE_START;
  for (size_t i = 1; i < last; i++)
    this->data_[i] = packet[i] ^ static_cast<uint8_t>(packet[i - 1] + SCRAMBLE_OFFSET);
  this->data_[last] = packet[last] ^ this->data_[1];

  if (this->is_acknowledgement())
    return true;
  const uint8_t security = this->data_[0] & SECURITY_MASK;
  if ((this->data_[0] & FRAGMENTED_OR_CYCLIC) != 0 || (this->data_[1] & ROUTED_MASK) != 0 ||
      (security != 0 && security != SECURITY_4_BYTE_MIC))
    return false;
  return this->size_ > (security != 0 ? SECURED_HEADER_SIZE : HEADER_SIZE);
}

std::span<const uint8_t> Frame::encode(std::span<uint8_t, MAX_SIZE> buffer) const {
  if (this->size_ == 0)
    return {};
  const size_t last = this->size_ - 1;
  buffer[0] = this->data_[0] ^ SCRAMBLE_START;
  for (size_t i = 1; i < last; i++)
    buffer[i] = this->data_[i] ^ static_cast<uint8_t>(buffer[i - 1] + SCRAMBLE_OFFSET);
  buffer[last] = this->data_[last] ^ this->data_[1];
  return buffer.first(this->size_);
}

bool Frame::decrypt(const Key &network_key) {
  if (!this->is_encrypted() || this->size_ <= SECURED_HEADER_SIZE)
    return false;
  const Nonce nonce = this->nonce_();
  uint8_t *payload = &this->data_[SECURED_HEADER_SIZE];
  return aes_ccm::auth_decrypt(network_key.data(), nonce.data(), nonce.size(), nullptr, 0, payload,
                               this->size_ - SECURED_HEADER_SIZE, payload, &this->data_[MIC_OFFSET], MIC_SIZE);
}

// The header and the counter. Whether the frame acknowledges another one is not protected.
Nonce Frame::nonce_() const {
  Nonce nonce;
  std::copy_n(this->data_.begin(), nonce.size(), nonce.begin());
  nonce[1] &= ~FLAG_ACKNOWLEDGES;
  return nonce;
}

std::span<const uint8_t> Frame::payload() const {
  const size_t offset = this->is_encrypted() ? SECURED_HEADER_SIZE : HEADER_SIZE;
  return std::span(this->data_).first(std::max<size_t>(this->size_, offset)).subspan(offset);
}

}  // namespace esphome::homematicip
