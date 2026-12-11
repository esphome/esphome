#pragma once

// Everything that knows the KNX frame formats lives in this file pair. It uses only the C++ standard
// library, so it also builds and runs on a PC for the unit tests.

#include <cstddef>
#include <cstdint>

namespace esphome::knx {

/// Group address from its three-level form, e.g. `ga(1, 2, 3)` for 1/2/3.
constexpr uint16_t ga(uint8_t main, uint8_t middle, uint8_t sub) {
  return static_cast<uint16_t>((main & 0x1F) << 11 | (middle & 0x07) << 8 | sub);
}

/// Individual address from its dotted form, e.g. `ia(1, 1, 250)` for 1.1.250.
constexpr uint16_t ia(uint8_t area, uint8_t line, uint8_t device) {
  return static_cast<uint16_t>((area & 0x0F) << 12 | (line & 0x0F) << 8 | device);
}

inline constexpr size_t ADDRESS_STR_SIZE = 10;  // "31/7/255" or "15.15.255" with the terminator

/// Write `main/middle/sub` into buf and return buf.
const char *format_group_address(uint16_t address, char *buf, size_t size);
/// Write `area.line.device` into buf and return buf.
const char *format_individual_address(uint16_t address, char *buf, size_t size);

enum class Service : uint8_t {
  SERVICE_READ,
  SERVICE_RESPONSE,
  SERVICE_WRITE,
};

inline constexpr size_t MAX_PAYLOAD = 14;
inline constexpr uint8_t PRIORITY_LOW = 3;
inline constexpr uint8_t DEFAULT_HOP_COUNT = 6;

/// One group telegram, independent of the medium it travels on.
struct Telegram {
  uint16_t source{0};
  uint16_t destination{0};
  Service service{Service::SERVICE_WRITE};
  uint8_t priority{PRIORITY_LOW};
  uint8_t hop_count{DEFAULT_HOP_COUNT};
  /// Number of bytes used in payload; 0 for a read.
  uint8_t payload_len{0};
  /// True when the value is 6 bits or fewer and travels in payload[0] inside the service byte.
  bool small_payload{false};
  uint8_t payload[MAX_PAYLOAD]{};
};

// --- Application data (shared by cEMI and, later, TP1 frames) ---

inline constexpr size_t MAX_APDU = MAX_PAYLOAD + 2;

/// Write the two service bytes and the data of t. Returns the byte count, or 0 if it does not fit.
size_t apdu_encode(const Telegram &t, uint8_t *buf, size_t cap);
/// Fill service and payload of out from the service bytes and data. Returns false for anything that is
/// not a group read, response or write.
bool apdu_decode(const uint8_t *buf, size_t len, Telegram &out);

// --- cEMI ---

inline constexpr size_t MAX_CEMI = 9 + MAX_APDU;

size_t cemi_encode(const Telegram &t, uint8_t *buf, size_t cap);
bool cemi_decode(const uint8_t *buf, size_t len, Telegram &out);

// --- KNXnet/IP routing ---

inline constexpr size_t KNXIP_HEADER_SIZE = 6;
inline constexpr size_t MAX_KNXIP_FRAME = KNXIP_HEADER_SIZE + MAX_CEMI;
/// Large enough for any standard frame with additional information.
inline constexpr size_t KNXIP_RECEIVE_BUFFER_SIZE = 128;

enum class FrameType : uint8_t {
  FRAME_TYPE_INVALID,       // not KNXnet/IP, or damaged
  FRAME_TYPE_IGNORED,       // valid, but nothing this component handles
  FRAME_TYPE_TELEGRAM,      // a group telegram, in RoutingFrame::telegram
  FRAME_TYPE_LOST_MESSAGE,  // a router dropped telegrams, count in RoutingFrame::value
  FRAME_TYPE_BUSY,          // a router asks senders to pause, milliseconds in RoutingFrame::value
};

struct RoutingFrame {
  Telegram telegram;
  uint16_t value{0};
};

FrameType knxip_decode(const uint8_t *buf, size_t len, RoutingFrame &out);
/// Wrap t as a routing indication. Returns the frame length, or 0 if it does not fit.
size_t knxip_encode(const Telegram &t, uint8_t *buf, size_t cap);

// --- Datapoint types ---

// The type is not sent on the bus; both ends must be configured with the same one.
enum class Dpt : uint8_t {
  DPT_1,      // 1 bit
  DPT_2,      // 2 bits: control and value
  DPT_3,      // 4 bits: direction and step
  DPT_5,      // 8 bit unsigned, raw
  DPT_5_001,  // 8 bit unsigned as 0..100 %
  DPT_5_003,  // 8 bit unsigned as 0..360 degrees
  DPT_6,      // 8 bit signed
  DPT_7,      // 16 bit unsigned
  DPT_8,      // 16 bit signed
  DPT_9,      // 16 bit float
  DPT_12,     // 32 bit unsigned
  DPT_13,     // 32 bit signed
  DPT_14,     // 32 bit float
  DPT_17,     // scene number 1..64, sent as 0..63
  // Scene control: a scene number, plus a "learn" bit that this type never sets and does not decode
  DPT_18 = DPT_17,
  // Same encoding as DPT 5: one-byte modes
  DPT_20 = DPT_5,
};

// Largest value that fits beside the service bits
inline constexpr uint8_t SMALL_PAYLOAD_MAX = 0x3F;

// In DPT 18.001 this bit asks the receiver to store the scene instead of calling it
inline constexpr uint8_t SCENE_LEARN = 0x80;
inline constexpr uint8_t SCENE_NUMBER_MASK = 0x3F;

/// True for a write of one scene byte whose learn bit equals learn.
inline bool is_scene(const Telegram &t, bool learn) {
  return t.service == Service::SERVICE_WRITE && !t.small_payload && t.payload_len == 1 &&
         ((t.payload[0] & SCENE_LEARN) != 0) == learn;
}
/// Scene number 1..64 of a telegram that passed is_scene().
inline uint8_t scene_number(const Telegram &t) { return (t.payload[0] & SCENE_NUMBER_MASK) + 1; }

/// True when the payload of t has the length the type requires.
bool dpt_matches(Dpt dpt, const Telegram &t);
/// Set the payload of t from value, limited to the range of the type. Returns false for NaN.
bool dpt_encode(Dpt dpt, float value, Telegram &t);
/// Returns false when the length does not match, the payload is the "invalid" marker of DPT 9, or a
/// scene byte has the learn bit set.
bool dpt_decode(Dpt dpt, const Telegram &t, float &value);

}  // namespace esphome::knx
