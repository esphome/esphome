#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace esphome::sx126x {

// The variable length packets of the TI CC1101 and its relatives: a length byte, the payload and a CRC, all whitened
// with PN9. The SX126x runs the same whitening in the other bit order, so it cannot undo it, and without that it does
// not know the length either. The driver therefore receives without the chip's length, CRC and whitening, and these
// functions do them.

/// The 64 byte FIFO of a CC1101 without the length byte.
static constexpr size_t CC1101_MAX_PAYLOAD_SIZE = 63;
/// The length byte and the CRC.
static constexpr size_t CC1101_OVERHEAD = 3;
static constexpr size_t CC1101_RAW_SIZE = CC1101_MAX_PAYLOAD_SIZE + CC1101_OVERHEAD;

/// The number of bytes that follow the sync word, given the first of them. 0 if that is not a possible length.
size_t cc1101_raw_size(uint8_t first_byte);
/// Moves the payload to the start of raw. Returns its size, or 0 if the CRC does not match.
size_t cc1101_decode(std::span<uint8_t> raw);
/// Writes the packet to raw and returns its size. The payload has at most CC1101_MAX_PAYLOAD_SIZE bytes.
size_t cc1101_encode(std::span<const uint8_t> payload, std::span<uint8_t, CC1101_RAW_SIZE> raw);

}  // namespace esphome::sx126x
