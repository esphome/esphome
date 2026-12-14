#pragma once

#include "esphome/components/modbus_base/modbus_helpers.h"
#include "esphome/core/helpers.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace esphome::modbus_tcp_uart {

static constexpr size_t MBAP_HEADER_SIZE = 7;

/// The MBAP length field counts unit and PDU: at least unit and function code, at most an RTU frame without its CRC.
constexpr bool mbap_length_valid(uint16_t length) { return length >= 2 && length <= modbus_base::MAX_RAW_SIZE; }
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

/// Writes the MBAP header for a PDU of 1 to modbus_base::MAX_PDU_SIZE bytes.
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
/// replies: buf holds what a server sends. buf holds at least 2 bytes.
inline size_t rtu_frame_length(const uint8_t *buf, size_t len, bool replies) {
  if (modbus_base::helpers::is_function_code_unknown_length(buf[1])) {
    return 0;
  }
  return replies ? modbus_base::helpers::server_frame_length(buf, len)
                 : modbus_base::helpers::client_frame_length(buf, len);
}

/// Finds the RTU frame at the start of buf: by the length its function code gives, else at the last length up to len
/// (at most modbus_base::MAX_FRAME_SIZE) whose CRC checks. A 0x00 right behind a frame keeps the CRC at 0, so it is
/// taken into it. replies: buf holds what a server sends; else what a client sends. *frame_len is set for FRAME.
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
  *frame_len = modbus_base::helpers::find_frame_end_by_crc(buf, len, modbus_base::helpers::CrcMatch::CRC_MATCH_LAST);
  if (*frame_len != 0) {
    return Take::TAKE_FRAME;
  }
  return len >= modbus_base::MAX_FRAME_SIZE ? Take::TAKE_BAD : Take::TAKE_NEED_MORE;
}

}  // namespace esphome::modbus_tcp_uart
