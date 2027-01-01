#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"

namespace esphome::homematicip {

using Key = std::array<uint8_t, 16>;
using Nonce = std::array<uint8_t, 13>;

static constexpr size_t MIC_SIZE = 4;

/// How long the radio sends a packet: 0.8 ms per byte, with 15 more bytes for preamble, sync word, length and CRC.
constexpr uint32_t airtime_us(size_t packet_size) { return (packet_size + 15) * 800; }

/// The kinds of frames that devices and access points exchange directly.
enum class Content : uint8_t {
  CONTENT_APPLICATION = 0,
  CONTENT_NETWORK_MANAGEMENT = 1,
  CONTENT_COUNTER = 4,
  CONTENT_FORWARDED = 0x10,  // From a router that passes on a message of another device
};

/// A frame as the radio sends it, except for the scrambling. It has 3 bytes of flags, the source and the destination.
/// An encrypted frame goes on with a counter and an integrity code. The payload is last. An acknowledgement is only the
/// two addresses, copied from the frame that it answers, so its destination comes first. See
/// https://github.com/FrameShiftLab/hmip-protocol-specs for more.
///
/// A router passes on messages between an access point and a device that do not reach each other. In the header, it is
/// the source or the destination, and the message starts with the address of the other one.
class Frame {
 public:
  static constexpr size_t MAX_SIZE = 61;

  Frame() = default;
  static Frame acknowledgement(const Frame &frame);
  // Both give no frame if the payload is empty or does not fit: it has up to 52 bytes, 44 if encrypted, and 41 if it
  // goes to a router
  static Frame plain(uint32_t source, uint32_t destination, Content content, std::span<const uint8_t> payload) {
    return Frame(static_cast<uint8_t>(content), source, destination, 0, payload);
  }
  /// The counter is part of the nonce, so never use one twice with the same key, not even after a restart.
  static Frame encrypted(uint32_t source, uint32_t destination, Content content, std::span<const uint8_t> payload,
                         uint32_t counter, const Key &network_key, uint32_t router = 0);

  /// Takes a packet from the radio. False if its size is wrong or its kind not supported: fragments, cyclic frames,
  /// those for a router, and those with a longer integrity code.
  bool decode(std::span<const uint8_t> packet);
  /// The packet for the radio, written to the buffer. Empty if there is no frame.
  std::span<const uint8_t> encode(std::span<uint8_t, MAX_SIZE> buffer) const;
  /// Decrypts the payload. If false, discard the frame: it was not encrypted, was changed, or has another key. A frame
  /// that someone recorded and sent again passes, so compare its counter with the last one as well.
  bool decrypt(const Key &network_key);

  /// No frame, as made by the default constructor.
  bool empty() const { return this->size_ == 0; }
  bool is_acknowledgement() const { return this->size_ == ACKNOWLEDGEMENT_SIZE; }
  // An acknowledgement has no flags, and so no content or counter either
  bool is_encrypted() const { return !this->is_acknowledgement() && (this->data_[0] & SECURITY_MASK) != 0; }
  /// The sender also acknowledges the frame it received before, instead of sending an acknowledgement of its own.
  bool acknowledges() const { return !this->is_acknowledgement() && (this->data_[1] & FLAG_ACKNOWLEDGES) != 0; }
  void set_acknowledges() { this->data_[1] |= FLAG_ACKNOWLEDGES; }
  Content content() const { return this->is_forwarded_() ? Content::CONTENT_FORWARDED : this->forwarded_content(); }
  /// That of the message which a router passed on.
  Content forwarded_content() const { return static_cast<Content>(this->data_[0] & CONTENT_MASK); }
  /// The device that sent the message, not the router. Like the payload, only valid once it is decrypted.
  uint32_t origin() const { return this->address_(this->is_forwarded_() ? this->header_size_() - ADDRESS_SIZE : 3); }
  uint32_t source() const { return this->address_(3); }
  uint32_t destination() const { return this->address_(this->is_acknowledgement() ? 0 : 6); }
  uint32_t counter() const { return encode_value<uint32_t>(&this->data_[COUNTER_OFFSET]); }
  /// Empty for an acknowledgement.
  std::span<const uint8_t> payload() const;

 protected:
  static constexpr size_t ACKNOWLEDGEMENT_SIZE = 6;
  static constexpr size_t HEADER_SIZE = 9;
  static constexpr size_t COUNTER_OFFSET = HEADER_SIZE;
  static constexpr size_t MIC_OFFSET = COUNTER_OFFSET + 4;
  static constexpr size_t SECURED_HEADER_SIZE = MIC_OFFSET + MIC_SIZE;
  static constexpr uint8_t SECURITY_MASK = 0x30;
  static constexpr uint8_t CONTENT_MASK = 0x0F;
  static constexpr uint8_t FLAG_ACKNOWLEDGES = 0x01;
  static constexpr uint8_t ROUTING_MASK = 0x78;
  static constexpr uint8_t FLAG_ROUTED = 0x08;
  static constexpr uint8_t FLAG_FORWARDED = 0x10;  // By a router, together with the one before
  static constexpr size_t ADDRESS_SIZE = 3;

  Frame(uint8_t control, uint32_t source, uint32_t destination, uint32_t router, std::span<const uint8_t> payload);
  bool is_forwarded_() const {
#ifdef USE_HOMEMATICIP_ROUTER
    return !this->is_acknowledgement() && (this->data_[1] & ROUTING_MASK) == (FLAG_ROUTED | FLAG_FORWARDED);
#else
    return false;
#endif
  }
  size_t header_size_() const {
    const bool is_routed = !this->is_acknowledgement() && (this->data_[1] & FLAG_ROUTED) != 0;
    return (this->is_encrypted() ? SECURED_HEADER_SIZE : HEADER_SIZE) + (is_routed ? ADDRESS_SIZE : 0);
  }
  uint32_t address_(size_t offset) const {
    return encode_uint24(this->data_[offset], this->data_[offset + 1], this->data_[offset + 2]);
  }

  std::array<uint8_t, MAX_SIZE> data_{};
  uint8_t size_{0};
};

/// Encrypts data in place and returns the integrity code. Never use a nonce twice with the same key.
std::array<uint8_t, MIC_SIZE> encrypt(const Key &key, std::span<const uint8_t, std::tuple_size_v<Nonce>> nonce,
                                      std::span<uint8_t> data);

}  // namespace esphome::homematicip
