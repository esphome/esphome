#include "knx_protocol.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>

namespace esphome::knx {

namespace {

// KNXnet/IP header: length 0x06, protocol version 0x10, service, total length
constexpr uint8_t KNXIP_HEADER_LENGTH = 0x06;
constexpr uint8_t KNXIP_VERSION = 0x10;
constexpr uint16_t KNXIP_ROUTING_INDICATION = 0x0530;
constexpr uint16_t KNXIP_ROUTING_LOST_MESSAGE = 0x0531;
constexpr uint16_t KNXIP_ROUTING_BUSY = 0x0532;

constexpr uint8_t CEMI_L_DATA_IND = 0x29;
constexpr uint8_t CEMI_CONTROL1_STANDARD = 0xB0;  // standard frame, no repeat, broadcast, no ack request
constexpr uint8_t CEMI_CONTROL1_STANDARD_FRAME = 0x80;
constexpr uint8_t CEMI_CONTROL2_GROUP = 0x80;

// Service code in the upper two bits of the second service byte
constexpr uint8_t APCI_READ = 0x00;
constexpr uint8_t APCI_RESPONSE = 0x40;
constexpr uint8_t APCI_WRITE = 0x80;
constexpr uint8_t APCI_MASK = 0xC0;
constexpr uint8_t SMALL_PAYLOAD_MASK = 0x3F;

constexpr uint16_t DPT9_INVALID = 0x7FFF;

constexpr uint16_t get_be16(const uint8_t *p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }
void put_be16(uint8_t *p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v >> 8);
  p[1] = static_cast<uint8_t>(v);
}
void put_be32(uint8_t *p, uint32_t v) {
  put_be16(p, static_cast<uint16_t>(v >> 16));
  put_be16(p + 2, static_cast<uint16_t>(v));
}

enum class DptKind : uint8_t {
  DPT_KIND_SMALL,
  DPT_KIND_UNSIGNED,
  DPT_KIND_SIGNED,
  DPT_KIND_FLOAT,
  DPT_KIND_SCENE,
};

struct DptInfo {
  DptKind kind;
  uint8_t size;  // bits for a small payload, bytes otherwise
  float range;   // value at the largest count for a scaled type, 0 for a plain count
};

// Indexed by Dpt
constexpr DptInfo DPT_TABLE[] = {
    {DptKind::DPT_KIND_SMALL, 1, 0.0f},       // DPT_1
    {DptKind::DPT_KIND_SMALL, 2, 0.0f},       // DPT_2
    {DptKind::DPT_KIND_SMALL, 4, 0.0f},       // DPT_3
    {DptKind::DPT_KIND_UNSIGNED, 1, 0.0f},    // DPT_5
    {DptKind::DPT_KIND_UNSIGNED, 1, 100.0f},  // DPT_5_001
    {DptKind::DPT_KIND_UNSIGNED, 1, 360.0f},  // DPT_5_003
    {DptKind::DPT_KIND_SIGNED, 1, 0.0f},      // DPT_6
    {DptKind::DPT_KIND_UNSIGNED, 2, 0.0f},    // DPT_7
    {DptKind::DPT_KIND_SIGNED, 2, 0.0f},      // DPT_8
    {DptKind::DPT_KIND_FLOAT, 2, 0.0f},       // DPT_9
    {DptKind::DPT_KIND_UNSIGNED, 4, 0.0f},    // DPT_12
    {DptKind::DPT_KIND_SIGNED, 4, 0.0f},      // DPT_13
    {DptKind::DPT_KIND_FLOAT, 4, 0.0f},       // DPT_14
    {DptKind::DPT_KIND_SCENE, 1, 0.0f},       // DPT_17
};

const DptInfo &dpt_info(Dpt dpt) {
  const auto index = static_cast<size_t>(dpt);
  return DPT_TABLE[index < std::size(DPT_TABLE) ? index : 0];
}

// Round to the nearest count and keep it inside [low, high]
double to_count(double value, double low, double high) { return std::clamp(std::round(value), low, high); }

uint16_t dpt9_encode(float value) {
  // Largest and smallest values the format can hold
  float scaled = std::clamp(value, -671088.64f, 670433.28f) * 100.0f;
  uint8_t exponent = 0;
  auto mantissa = static_cast<int32_t>(std::lround(scaled));
  while (mantissa < -2048 || mantissa > 2047) {
    scaled /= 2.0f;
    exponent++;
    mantissa = static_cast<int32_t>(std::lround(scaled));
  }
  return static_cast<uint16_t>((mantissa < 0 ? 0x8000 : 0) | exponent << 11 | (mantissa & 0x07FF));
}

float dpt9_decode(uint16_t raw) {
  int mantissa = raw & 0x07FF;
  if (raw & 0x8000)
    mantissa -= 2048;
  const int exponent = (raw >> 11) & 0x0F;
  return 0.01f * static_cast<float>(mantissa) * static_cast<float>(1 << exponent);
}

}  // namespace

const char *format_group_address(uint16_t address, char *buf, size_t size) {
  snprintf(buf, size, "%u/%u/%u", address >> 11, (address >> 8) & 0x07, address & 0xFF);
  return buf;
}

const char *format_individual_address(uint16_t address, char *buf, size_t size) {
  snprintf(buf, size, "%u.%u.%u", address >> 12, (address >> 8) & 0x0F, address & 0xFF);
  return buf;
}

size_t apdu_encode(const Telegram &t, uint8_t *buf, size_t cap) {
  const bool is_read = t.service == Service::SERVICE_READ;
  const bool in_service_byte = is_read || t.small_payload || t.payload_len == 0;
  const size_t data_len = in_service_byte ? 0 : t.payload_len;
  if (data_len > MAX_PAYLOAD || cap < 2 + data_len)
    return 0;
  uint8_t apci = APCI_READ;
  if (t.service == Service::SERVICE_RESPONSE) {
    apci = APCI_RESPONSE;
  } else if (t.service == Service::SERVICE_WRITE) {
    apci = APCI_WRITE;
  }
  if (!is_read && t.small_payload && t.payload_len > 0)
    apci |= t.payload[0] & SMALL_PAYLOAD_MASK;
  buf[0] = 0;  // unnumbered data, upper service bits 0
  buf[1] = apci;
  memcpy(buf + 2, t.payload, data_len);
  return 2 + data_len;
}

bool apdu_decode(const uint8_t *buf, size_t len, Telegram &out) {
  // Byte 0 is non-zero for connection-oriented frames and for services other than group values
  if (len < 2 || len > MAX_APDU || buf[0] != 0)
    return false;
  const uint8_t apci = buf[1] & APCI_MASK;
  const size_t data_len = len - 2;
  out.small_payload = false;
  out.payload_len = 0;
  if (apci == APCI_READ) {
    if (data_len != 0 || (buf[1] & SMALL_PAYLOAD_MASK) != 0)
      return false;
    out.service = Service::SERVICE_READ;
    return true;
  }
  if (apci == APCI_RESPONSE) {
    out.service = Service::SERVICE_RESPONSE;
  } else if (apci == APCI_WRITE) {
    out.service = Service::SERVICE_WRITE;
  } else {
    return false;
  }
  if (data_len == 0) {
    out.small_payload = true;
    out.payload_len = 1;
    out.payload[0] = buf[1] & SMALL_PAYLOAD_MASK;
  } else {
    out.payload_len = static_cast<uint8_t>(data_len);
    memcpy(out.payload, buf + 2, data_len);
  }
  return true;
}

size_t cemi_encode(const Telegram &t, uint8_t *buf, size_t cap) {
  if (cap < 9)
    return 0;
  const size_t apdu_len = apdu_encode(t, buf + 9, cap - 9);
  if (apdu_len == 0)
    return 0;
  buf[0] = CEMI_L_DATA_IND;
  buf[1] = 0;  // no additional information
  buf[2] = static_cast<uint8_t>(CEMI_CONTROL1_STANDARD | (t.priority & 0x03) << 2);
  buf[3] = static_cast<uint8_t>(CEMI_CONTROL2_GROUP | (t.hop_count & 0x07) << 4);
  put_be16(buf + 4, t.source);
  put_be16(buf + 6, t.destination);
  buf[8] = static_cast<uint8_t>(apdu_len - 1);
  return 9 + apdu_len;
}

bool cemi_decode(const uint8_t *buf, size_t len, Telegram &out) {
  if (len < 2 || buf[0] != CEMI_L_DATA_IND)
    return false;
  const size_t info_len = buf[1];
  // Control (2), source (2), destination (2), length (1) and at least the two service bytes
  if (len < 2 + info_len + 9)
    return false;
  const uint8_t *p = buf + 2 + info_len;
  if ((p[0] & CEMI_CONTROL1_STANDARD_FRAME) == 0 || (p[1] & CEMI_CONTROL2_GROUP) == 0)
    return false;
  const size_t apdu_len = static_cast<size_t>(p[6]) + 1;
  if (len != 2 + info_len + 7 + apdu_len)
    return false;
  out.priority = (p[0] >> 2) & 0x03;
  out.hop_count = (p[1] >> 4) & 0x07;
  out.source = get_be16(p + 2);
  out.destination = get_be16(p + 4);
  return apdu_decode(p + 7, apdu_len, out);
}

FrameType knxip_decode(const uint8_t *buf, size_t len, RoutingFrame &out) {
  if (len < KNXIP_HEADER_SIZE || buf[0] != KNXIP_HEADER_LENGTH || buf[1] != KNXIP_VERSION || get_be16(buf + 4) != len)
    return FrameType::FRAME_TYPE_INVALID;
  const uint8_t *body = buf + KNXIP_HEADER_SIZE;
  const size_t body_len = len - KNXIP_HEADER_SIZE;
  switch (get_be16(buf + 2)) {
    case KNXIP_ROUTING_INDICATION:
      // A valid frame that is not a group telegram (extended frame, device management) is not an error
      return cemi_decode(body, body_len, out.telegram) ? FrameType::FRAME_TYPE_TELEGRAM : FrameType::FRAME_TYPE_IGNORED;
    case KNXIP_ROUTING_LOST_MESSAGE:
      // Structure length, device state, number of lost messages
      if (body_len < 4)
        return FrameType::FRAME_TYPE_INVALID;
      out.value = get_be16(body + 2);
      return FrameType::FRAME_TYPE_LOST_MESSAGE;
    case KNXIP_ROUTING_BUSY:
      // Structure length, device state, wait time in ms, control field
      if (body_len < 4)
        return FrameType::FRAME_TYPE_INVALID;
      out.value = get_be16(body + 2);
      return FrameType::FRAME_TYPE_BUSY;
    default:
      return FrameType::FRAME_TYPE_IGNORED;
  }
}

size_t knxip_encode(const Telegram &t, uint8_t *buf, size_t cap) {
  if (cap < KNXIP_HEADER_SIZE)
    return 0;
  const size_t cemi_len = cemi_encode(t, buf + KNXIP_HEADER_SIZE, cap - KNXIP_HEADER_SIZE);
  if (cemi_len == 0)
    return 0;
  const size_t total = KNXIP_HEADER_SIZE + cemi_len;
  buf[0] = KNXIP_HEADER_LENGTH;
  buf[1] = KNXIP_VERSION;
  put_be16(buf + 2, KNXIP_ROUTING_INDICATION);
  put_be16(buf + 4, static_cast<uint16_t>(total));
  return total;
}

bool dpt_matches(Dpt dpt, const Telegram &t) {
  const DptInfo &info = dpt_info(dpt);
  if (info.kind == DptKind::DPT_KIND_SMALL)
    return t.small_payload && t.payload_len == 1;
  return !t.small_payload && t.payload_len == info.size;
}

bool dpt_encode(Dpt dpt, float value, Telegram &t) {
  if (std::isnan(value))
    return false;
  const DptInfo &info = dpt_info(dpt);
  t.small_payload = info.kind == DptKind::DPT_KIND_SMALL;
  t.payload_len = t.small_payload ? 1 : info.size;
  const unsigned bits = info.size * 8;
  switch (info.kind) {
    case DptKind::DPT_KIND_SMALL:
      t.payload[0] = static_cast<uint8_t>(to_count(value, 0, (1 << info.size) - 1));
      break;
    case DptKind::DPT_KIND_UNSIGNED: {
      const double max_count = std::ldexp(1.0, bits) - 1;
      // Multiply before dividing so that 50 % is exactly 127.5 counts and rounds up
      const float counts = info.range == 0.0f ? value : value * static_cast<float>(max_count) / info.range;
      const auto raw = static_cast<uint32_t>(to_count(counts, 0, max_count));
      for (unsigned i = 0; i < info.size; i++)
        t.payload[i] = static_cast<uint8_t>(raw >> (8 * (info.size - 1 - i)));
      break;
    }
    case DptKind::DPT_KIND_SIGNED: {
      const double limit = std::ldexp(1.0, bits - 1);
      const auto raw = static_cast<uint32_t>(static_cast<int32_t>(to_count(value, -limit, limit - 1)));
      for (unsigned i = 0; i < info.size; i++)
        t.payload[i] = static_cast<uint8_t>(raw >> (8 * (info.size - 1 - i)));
      break;
    }
    case DptKind::DPT_KIND_FLOAT:
      if (info.size == 2) {
        put_be16(t.payload, dpt9_encode(value));
      } else {
        uint32_t raw;
        memcpy(&raw, &value, sizeof(raw));
        put_be32(t.payload, raw);
      }
      break;
    case DptKind::DPT_KIND_SCENE:
      t.payload[0] = static_cast<uint8_t>(to_count(value, 1, SCENE_NUMBER_MASK + 1) - 1);
      break;
  }
  return true;
}

bool dpt_decode(Dpt dpt, const Telegram &t, float &value) {
  if (!dpt_matches(dpt, t))
    return false;
  const DptInfo &info = dpt_info(dpt);
  uint32_t raw = 0;
  for (unsigned i = 0; i < t.payload_len; i++)
    raw = raw << 8 | t.payload[i];
  switch (info.kind) {
    case DptKind::DPT_KIND_SMALL:
      value = static_cast<float>(raw & ((1u << info.size) - 1));
      break;
    case DptKind::DPT_KIND_UNSIGNED:
      value = static_cast<float>(raw);
      if (info.range != 0.0f)
        value = value * info.range / static_cast<float>((1u << (info.size * 8)) - 1);
      break;
    case DptKind::DPT_KIND_SIGNED:
      if (info.size == 1) {
        value = static_cast<float>(static_cast<int8_t>(raw));
      } else if (info.size == 2) {
        value = static_cast<float>(static_cast<int16_t>(raw));
      } else {
        value = static_cast<float>(static_cast<int32_t>(raw));
      }
      break;
    case DptKind::DPT_KIND_FLOAT:
      if (info.size == 2) {
        if (raw == DPT9_INVALID)
          return false;
        value = dpt9_decode(static_cast<uint16_t>(raw));
      } else {
        memcpy(&value, &raw, sizeof(value));
      }
      break;
    case DptKind::DPT_KIND_SCENE:
      if ((raw & SCENE_LEARN) != 0)
        return false;
      value = static_cast<float>((raw & SCENE_NUMBER_MASK) + 1);
      break;
  }
  return true;
}

}  // namespace esphome::knx
