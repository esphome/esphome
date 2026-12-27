#include "cc1101_framing.h"

#include <algorithm>

#include "esphome/core/helpers.h"

namespace esphome::sx126x {

static void apply_whitening(std::span<uint8_t> data) {
  uint16_t state = 0x1FF;
  for (uint8_t &byte : data) {
    byte ^= state & 0xFF;
    for (uint8_t bit = 0; bit < 8; bit++)
      state = (state >> 1) | (((state ^ (state >> 5)) & 1) << 8);
  }
}

static uint16_t packet_crc(std::span<const uint8_t> data) { return crc16be(data.data(), data.size(), 0xFFFF, 0x8005); }

size_t cc1101_raw_size(uint8_t first_byte) {
  const size_t size = first_byte ^ 0xFF;  // The whitening starts with 0xFF
  return size == 0 || size > CC1101_MAX_PAYLOAD_SIZE ? 0 : size + CC1101_OVERHEAD;
}

size_t cc1101_decode(std::span<uint8_t> raw) {
  if (raw.empty())
    return 0;
  apply_whitening(raw);
  const size_t size = raw[0];
  if (size == 0 || size + CC1101_OVERHEAD > raw.size())
    return 0;
  if (packet_crc(raw.first(size + 1)) != encode_uint16(raw[size + 1], raw[size + 2]))
    return 0;
  std::copy_n(raw.begin() + 1, size, raw.begin());
  return size;
}

size_t cc1101_encode(std::span<const uint8_t> payload, std::span<uint8_t, CC1101_RAW_SIZE> raw) {
  const size_t size = payload.size();
  raw[0] = size;
  std::copy(payload.begin(), payload.end(), raw.begin() + 1);
  put_be16(raw.data() + size + 1, packet_crc(raw.first(size + 1)));
  apply_whitening(raw.first(size + CC1101_OVERHEAD));
  return size + CC1101_OVERHEAD;
}

}  // namespace esphome::sx126x
