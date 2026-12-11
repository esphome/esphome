#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "esphome/core/frame_reader.h"

namespace esphome::genibus {

// Start delimiters (SD)
static constexpr uint8_t START_REQUEST = 0x27;
static constexpr uint8_t START_REPLY = 0x24;
static constexpr uint8_t START_MESSAGE = 0x26;

// SD, LE, DA, SA, ..., CRC high, CRC low; LE counts DA up to the last data byte
static constexpr size_t FRAME_OVERHEAD = 4;
static constexpr size_t MIN_FRAME_SIZE = FRAME_OVERHEAD + 2;
static constexpr size_t MAX_FRAME_SIZE = FRAME_OVERHEAD + 255;
static constexpr uint8_t CLASS_DATA_OBJECT = 10;
// Operation in bits 7-6 of the second APDU byte of a request; bits 5-0 hold the data length
static constexpr uint8_t OPERATION_GET = 0x00;
static constexpr uint8_t APDU_LENGTH_MASK = 0x3F;
// status, type (2), version, size (3)
static constexpr size_t DATA_OBJECT_HEADER_SIZE = 7;
// ACK code of a reply APDU: the data item ID is unknown
static constexpr uint8_t ACK_UNKNOWN_ID = 2;
// The only data byte of a class 10 reply to a GET of an object the device does not have
static constexpr uint8_t DATA_OBJECT_STATUS_MISSING = 4;

/// CRC-16/GENIBUS of LE up to the last data byte.
uint16_t frame_crc(const uint8_t *data, size_t len);

/// Build a request frame around apdus into out; returns its size, or 0 when it does not fit.
size_t build_request(std::span<uint8_t> out, uint8_t destination, uint8_t source, std::span<const uint8_t> apdus);

/// Write the 5 byte class 10 GET APDU of object/sub_id, as the Grundfos GO app sends it; returns the pointer past it.
uint8_t *put_get_object(uint8_t *dst, uint8_t object, uint16_t sub_id);

/// One APDU; data points into the frame.
struct Apdu {
  uint8_t data_class;
  uint8_t ack;  // bits 7-6 of the second byte: ACK code of a reply (0 ok), operation of a request
  std::span<const uint8_t> data;
};

/// Walks the APDUs of a frame's data.
class ApduReader {
 public:
  explicit ApduReader(std::span<const uint8_t> apdus) : rest_(apdus) {}
  /// Read the next APDU; false at the end or when its length does not fit.
  bool next(Apdu &apdu);
  bool at_end() const { return this->rest_.empty(); }

 protected:
  std::span<const uint8_t> rest_;
};

/// A class 10 data object of a reply; body points into the frame.
struct DataObject {
  uint8_t status;
  uint16_t type;
  uint8_t version;
  std::span<const uint8_t> body;
};

/// Parse a class 10 reply APDU with ACK 0 whose size field matches its body.
bool parse_data_object(const Apdu &apdu, DataObject &object);

/// Whether a reply to a class 10 GET says the device lacks the object: ACK 2, or ACK 0 with the single data byte 4
/// as an ALPHA3 sends it. To a SET, that byte means the write failed.
bool is_object_missing(const Apdu &apdu);

/// Whether the CRC at the end of a frame matches.
bool frame_crc_ok(std::span<const uint8_t> frame);
/// The APDUs of a frame of at least MIN_FRAME_SIZE bytes.
inline std::span<const uint8_t> frame_apdus(std::span<const uint8_t> frame) {
  return frame.subspan(4, frame.size() - MIN_FRAME_SIZE);
}

template<uint8_t SD>
using GeniFrameFormat = FrameFormat<FrameHeader<SD>, PayloadLengthU8<LengthField{.offset = 1, .trailer = 2}>,
                                    FrameMinLength<MIN_FRAME_SIZE>>;
/// Collects frames from bytes that may arrive in any chunks.
using GeniFrameReader = LengthFrameReader<MAX_FRAME_SIZE, GeniFrameFormat<START_REPLY>, GeniFrameFormat<START_REQUEST>,
                                          GeniFrameFormat<START_MESSAGE>>;

}  // namespace esphome::genibus
