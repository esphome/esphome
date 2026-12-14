#pragma once

#include "esphome/core/helpers.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace esphome::modbus_tcp_uart {

static constexpr size_t MBAP_HEADER_SIZE = 7;
static constexpr size_t MBAP_MAX_LENGTH = 254;

// Unit, PDU of at most 253 bytes, and CRC: the MBAP length field covers unit and PDU.
static constexpr size_t RTU_MAX_SIZE = MBAP_MAX_LENGTH + 2;
// An exception reply sets this bit in its function code.
static constexpr uint8_t EXCEPTION_FLAG = 0x80;
// [App 7] Gateway Target Device Failed to Respond.
static constexpr uint8_t EXCEPTION_GATEWAY_TARGET_FAILED = 0x0B;

/// The MBAP length field counts unit and PDU: at least unit and function code.
constexpr bool mbap_length_valid(uint16_t length) { return length >= 2 && length <= MBAP_MAX_LENGTH; }
/// Size of the whole frame: transaction id, protocol id and length field, then the bytes the length counts.
constexpr size_t mbap_frame_size(uint16_t length) { return 6u + length; }

struct Mbap {
  const uint8_t *pdu;
  size_t pdu_len;
  uint16_t txn;
  uint8_t unit;
};

enum class Take : uint8_t {
  TAKE_NEED_MORE,
  TAKE_BAD,
  TAKE_FRAME,
};

/// Finds the MBAP frame at the start of buf. *used is the frame size for FRAME. For BAD it is the size the header
/// announces, which may exceed len, or 0 when the length field is not usable.
inline Take take_mbap(const uint8_t *buf, size_t len, Mbap *out, size_t *used) {
  *used = 0;
  if (len < MBAP_HEADER_SIZE) {
    return Take::TAKE_NEED_MORE;
  }
  uint16_t proto = encode_uint16(buf[2], buf[3]);
  uint16_t length = encode_uint16(buf[4], buf[5]);
  if (!mbap_length_valid(length)) {
    return Take::TAKE_BAD;
  }
  const size_t size = mbap_frame_size(length);
  if (proto != 0) {
    *used = size;
    return Take::TAKE_BAD;
  }
  if (len < size) {
    return Take::TAKE_NEED_MORE;
  }
  out->txn = encode_uint16(buf[0], buf[1]);
  out->unit = buf[6];
  out->pdu = buf + MBAP_HEADER_SIZE;
  out->pdu_len = length - 1;
  *used = size;
  return Take::TAKE_FRAME;
}

/// Bytes missing from the MBAP frame started after the whole frames in buf: up to its header while the length is not
/// in yet, then up to its end. 0 when buf ends where a frame ends, or the started frame has an unusable length.
inline size_t mbap_missing(const uint8_t *buf, size_t len) {
  size_t pos = 0;
  while (pos < len) {
    const size_t left = len - pos;
    if (left < MBAP_HEADER_SIZE) {
      return MBAP_HEADER_SIZE - left;
    }
    const uint16_t length = encode_uint16(buf[pos + 4], buf[pos + 5]);
    if (!mbap_length_valid(length)) {
      return 0;
    }
    const size_t size = mbap_frame_size(length);
    if (left < size) {
      return size - left;
    }
    pos += size;
  }
  return 0;
}

/// Writes the MBAP header for a PDU of 1 to MBAP_MAX_LENGTH - 1 bytes.
inline void write_mbap_header(uint8_t *dst, uint16_t txn, uint8_t unit, size_t pdu_len) {
  put_be16(dst, txn);
  put_be16(dst + 2, 0);
  put_be16(dst + 4, static_cast<uint16_t>(pdu_len + 1));
  dst[6] = unit;
}

/// Writes header and PDU. dst holds at least MBAP_HEADER_SIZE + pdu_len bytes. Returns the frame length.
inline size_t write_mbap(uint8_t *dst, uint16_t txn, uint8_t unit, const uint8_t *pdu, size_t pdu_len) {
  write_mbap_header(dst, txn, unit, pdu_len);
  std::memcpy(dst + MBAP_HEADER_SIZE, pdu, pdu_len);
  return MBAP_HEADER_SIZE + pdu_len;
}

/// Length of the RTU frame at the start of buf as its function code gives it, or 0 for a code without a known length.
/// replies: buf holds what a server sends. buf holds at least 2 bytes. A link without a modbus hub needs this copy of
/// the modbus component's server_frame_length() and client_frame_length().
inline size_t rtu_frame_length(const uint8_t *buf, size_t len, bool replies) {
  static constexpr uint8_t MAX_READ_BYTES = 250;         // 2000 coils or 125 registers
  static constexpr uint8_t MAX_WRITE_BYTES = 246;        // 1968 coils or 123 registers
  static constexpr uint8_t MAX_FILE_RECORD_BYTES = 251;  // a 253-byte PDU less function code and byte count
  static constexpr uint8_t MAX_READ_WRITE_BYTES = 242;   // 121 registers to write
  static constexpr uint8_t MAX_FIFO_BYTES = 64;          // FIFO count and 31 values
  // A byte count is 0 until it arrives, and capped at these limits.
  const auto count = [buf, len](size_t at, uint8_t max) -> size_t { return len > at ? std::min(buf[at], max) : 0; };
  // Every frame has unit, function code and CRC: 4 bytes.
  if ((buf[1] & EXCEPTION_FLAG) != 0) {
    return 5;  // plus the exception code
  }
  switch (buf[1]) {
    case 0x01:  // reads: address and quantity; the reply has a byte count and data
    case 0x02:
    case 0x03:
    case 0x04:
      return replies ? 5 + count(2, MAX_READ_BYTES) : 8;
    case 0x05:  // single writes: address and value, echoed
    case 0x06:
      return 8;
    case 0x0F:  // multiple writes: address, quantity, byte count and data; the reply has address and quantity
    case 0x10:
      return replies ? 8 : 9 + count(6, MAX_WRITE_BYTES);
    case 0x14:  // file records: byte count and data
    case 0x15:
      return 5 + count(2, MAX_FILE_RECORD_BYTES);
    case 0x16:  // mask write: address, AND mask and OR mask, echoed
      return 10;
    case 0x17:  // read/write multiple: two addresses and quantities, byte count and data; the reply as a read
      return replies ? 5 + count(2, MAX_READ_BYTES) : 13 + count(10, MAX_READ_WRITE_BYTES);
    case 0x18:  // read FIFO queue: the request has its pointer address; the reply has a 2-byte byte count, at most 64
      if (!replies) {
        return 6;
      }
      return 6 + (len > 3 ? std::min<size_t>(encode_uint16(buf[2], buf[3]), MAX_FIFO_BYTES) : 0);
    default:
      return 0;
  }
}

/// Finds the RTU frame at the start of buf: by the length its function code gives, else at the last length up to len
/// (at most RTU_MAX_SIZE) whose CRC checks. A 0x00 right behind a frame keeps the CRC at 0, so it is taken into it.
/// replies: buf holds what a server sends; else what a client sends. *frame_len is set for FRAME.
inline Take take_rtu(const uint8_t *buf, size_t len, bool replies, size_t *frame_len) {
  *frame_len = 0;
  if (len < 2) {
    return Take::TAKE_NEED_MORE;
  }
  const size_t want = rtu_frame_length(buf, len, replies);
  if (want != 0) {
    if (len < want) {
      return Take::TAKE_NEED_MORE;
    }
    if (crc16(buf, static_cast<uint16_t>(want)) != 0) {
      return Take::TAKE_BAD;
    }
    *frame_len = want;
    return Take::TAKE_FRAME;
  }
  uint16_t crc = 0xFFFF;
  size_t last_match = 0;
  for (size_t n = 1; n <= len && n <= RTU_MAX_SIZE; n++) {
    crc = crc16(buf + n - 1, 1, crc);
    if (n >= 4 && crc == 0) {
      last_match = n;
    }
  }
  if (last_match != 0) {
    *frame_len = last_match;
    return Take::TAKE_FRAME;
  }
  return len >= RTU_MAX_SIZE ? Take::TAKE_BAD : Take::TAKE_NEED_MORE;
}

}  // namespace esphome::modbus_tcp_uart
