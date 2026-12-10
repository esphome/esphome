#include <gtest/gtest.h>

#include <cmath>
#include <cstring>
#include <vector>

#include "esphome/components/knx/knx_protocol.h"

namespace esphome::knx::testing {

using Bytes = std::vector<uint8_t>;

static Bytes encode(const Telegram &t) {
  uint8_t buf[MAX_KNXIP_FRAME];
  const size_t len = knxip_encode(t, buf, sizeof(buf));
  return {buf, buf + len};
}

static Telegram make(uint16_t source, uint16_t destination, Service service) {
  Telegram t;
  t.source = source;
  t.destination = destination;
  t.service = service;
  return t;
}

TEST(KnxAddress, Encoding) {
  EXPECT_EQ(ga(1, 2, 3), 0x0A03);
  EXPECT_EQ(ga(31, 7, 255), 0xFFFF);
  EXPECT_EQ(ia(1, 1, 250), 0x11FA);
  char buf[ADDRESS_STR_SIZE];
  EXPECT_STREQ(format_group_address(0xFFFF, buf, sizeof(buf)), "31/7/255");
  EXPECT_STREQ(format_group_address(0x0A03, buf, sizeof(buf)), "1/2/3");
  EXPECT_STREQ(format_individual_address(0xFFFF, buf, sizeof(buf)), "15.15.255");
  EXPECT_STREQ(format_individual_address(0x11FA, buf, sizeof(buf)), "1.1.250");
}

TEST(KnxIp, EncodeWriteBool) {
  Telegram t = make(ia(1, 1, 255), ga(1, 1, 1), Service::SERVICE_WRITE);
  ASSERT_TRUE(dpt_encode(Dpt::DPT_1, 1.0f, t));
  EXPECT_EQ(encode(t), (Bytes{0x06, 0x10, 0x05, 0x30, 0x00, 0x11, 0x29, 0x00, 0xBC, 0xE0, 0x11, 0xFF, 0x09, 0x01, 0x01,
                              0x00, 0x81}));
}

TEST(KnxIp, EncodeRead) {
  Telegram t = make(ia(1, 1, 250), ga(1, 2, 3), Service::SERVICE_READ);
  EXPECT_EQ(encode(t), (Bytes{0x06, 0x10, 0x05, 0x30, 0x00, 0x11, 0x29, 0x00, 0xBC, 0xE0, 0x11, 0xFA, 0x0A, 0x03, 0x01,
                              0x00, 0x00}));
}

TEST(KnxIp, EncodeWriteFloat) {
  Telegram t = make(ia(1, 1, 255), ga(1, 2, 3), Service::SERVICE_WRITE);
  ASSERT_TRUE(dpt_encode(Dpt::DPT_9, 21.5f, t));
  EXPECT_EQ(encode(t), (Bytes{0x06, 0x10, 0x05, 0x30, 0x00, 0x13, 0x29, 0x00, 0xBC, 0xE0, 0x11, 0xFF, 0x0A, 0x03, 0x03,
                              0x00, 0x80, 0x0C, 0x33}));
}

TEST(KnxIp, EncodeNeedsRoom) {
  Telegram t = make(1, 2, Service::SERVICE_WRITE);
  ASSERT_TRUE(dpt_encode(Dpt::DPT_9, 21.5f, t));
  uint8_t buf[MAX_KNXIP_FRAME];
  for (size_t cap = 0; cap < 19; cap++)
    EXPECT_EQ(knxip_encode(t, buf, cap), 0u) << cap;
  EXPECT_EQ(knxip_encode(t, buf, 19), 19u);
}

TEST(KnxIp, DecodeRoundTrip) {
  for (Service service : {Service::SERVICE_READ, Service::SERVICE_RESPONSE, Service::SERVICE_WRITE}) {
    for (uint8_t len = 0; len <= MAX_PAYLOAD; len++) {
      for (bool small : {false, true}) {
        if (small && len != 1)
          continue;
        Telegram t = make(0x11FF, 0x0A03, service);
        t.priority = 1;
        t.hop_count = 5;
        if (service != Service::SERVICE_READ) {
          t.payload_len = len;
          t.small_payload = small;
          for (uint8_t i = 0; i < len; i++)
            t.payload[i] = small ? 0x2A : static_cast<uint8_t>(0xA0 + i);
        }
        const Bytes frame = encode(t);
        ASSERT_FALSE(frame.empty());
        RoutingFrame out;
        ASSERT_EQ(knxip_decode(frame.data(), frame.size(), out), FrameType::FRAME_TYPE_TELEGRAM);
        const Telegram &r = out.telegram;
        EXPECT_EQ(r.source, t.source);
        EXPECT_EQ(r.destination, t.destination);
        EXPECT_EQ(r.service, t.service);
        EXPECT_EQ(r.priority, 1);
        EXPECT_EQ(r.hop_count, 5);
        if (service == Service::SERVICE_READ) {
          EXPECT_EQ(r.payload_len, 0);
        } else if (len == 0) {
          // An empty write cannot be told apart from a small payload of 0
          EXPECT_TRUE(r.small_payload);
          EXPECT_EQ(r.payload_len, 1);
          EXPECT_EQ(r.payload[0], 0);
        } else {
          EXPECT_EQ(r.small_payload, small);
          ASSERT_EQ(r.payload_len, len);
          EXPECT_EQ(memcmp(r.payload, t.payload, len), 0);
        }
      }
    }
  }
}

TEST(KnxIp, DecodeSkipsAdditionalInfo) {
  const Bytes frame{0x06, 0x10, 0x05, 0x30, 0x00, 0x14, 0x29, 0x03, 0xAA, 0xBB,
                    0xCC, 0xBC, 0xE0, 0x11, 0xFF, 0x09, 0x01, 0x01, 0x00, 0x81};
  RoutingFrame out;
  ASSERT_EQ(knxip_decode(frame.data(), frame.size(), out), FrameType::FRAME_TYPE_TELEGRAM);
  EXPECT_EQ(out.telegram.destination, ga(1, 1, 1));
  float value = 0;
  EXPECT_TRUE(dpt_decode(Dpt::DPT_1, out.telegram, value));
  EXPECT_EQ(value, 1.0f);
}

struct BadFrame {
  const char *name;
  Bytes frame;
  FrameType expected;
};

class KnxIpBadFrame : public ::testing::TestWithParam<BadFrame> {};

TEST_P(KnxIpBadFrame, Rejected) {
  const BadFrame &param = GetParam();
  RoutingFrame out;
  EXPECT_EQ(knxip_decode(param.frame.data(), param.frame.size(), out), param.expected);
}

INSTANTIATE_TEST_SUITE_P(
    Frames, KnxIpBadFrame,
    ::testing::Values(
        BadFrame{"empty", {}, FrameType::FRAME_TYPE_INVALID},
        BadFrame{"short_header", {0x06, 0x10, 0x05, 0x30, 0x00}, FrameType::FRAME_TYPE_INVALID},
        BadFrame{"wrong_header_length",
                 {0x07, 0x10, 0x05, 0x30, 0x00, 0x11, 0x29, 0x00, 0xBC, 0xE0, 0x11, 0xFF, 0x09, 0x01, 0x01, 0x00, 0x81},
                 FrameType::FRAME_TYPE_INVALID},
        BadFrame{"wrong_version",
                 {0x06, 0x20, 0x05, 0x30, 0x00, 0x11, 0x29, 0x00, 0xBC, 0xE0, 0x11, 0xFF, 0x09, 0x01, 0x01, 0x00, 0x81},
                 FrameType::FRAME_TYPE_INVALID},
        BadFrame{"total_length_too_long",
                 {0x06, 0x10, 0x05, 0x30, 0x00, 0x12, 0x29, 0x00, 0xBC, 0xE0, 0x11, 0xFF, 0x09, 0x01, 0x01, 0x00, 0x81},
                 FrameType::FRAME_TYPE_INVALID},
        BadFrame{"truncated",
                 {0x06, 0x10, 0x05, 0x30, 0x00, 0x10, 0x29, 0x00, 0xBC, 0xE0, 0x11, 0xFF, 0x09, 0x01, 0x01, 0x00},
                 FrameType::FRAME_TYPE_IGNORED},
        BadFrame{"additional_info_past_end",
                 {0x06, 0x10, 0x05, 0x30, 0x00, 0x11, 0x29, 0xFF, 0xBC, 0xE0, 0x11, 0xFF, 0x09, 0x01, 0x01, 0x00, 0x81},
                 FrameType::FRAME_TYPE_IGNORED},
        BadFrame{"data_length_past_end",
                 {0x06, 0x10, 0x05, 0x30, 0x00, 0x11, 0x29, 0x00, 0xBC, 0xE0, 0x11, 0xFF, 0x09, 0x01, 0x05, 0x00, 0x81},
                 FrameType::FRAME_TYPE_IGNORED},
        BadFrame{"extended_frame",
                 {0x06, 0x10, 0x05, 0x30, 0x00, 0x11, 0x29, 0x00, 0x3C, 0xE0, 0x11, 0xFF, 0x09, 0x01, 0x01, 0x00, 0x81},
                 FrameType::FRAME_TYPE_IGNORED},
        BadFrame{"individual_destination",
                 {0x06, 0x10, 0x05, 0x30, 0x00, 0x11, 0x29, 0x00, 0xBC, 0x60, 0x11, 0xFF, 0x11, 0x01, 0x01, 0x00, 0x81},
                 FrameType::FRAME_TYPE_IGNORED},
        BadFrame{"request_message_code",
                 {0x06, 0x10, 0x05, 0x30, 0x00, 0x11, 0x11, 0x00, 0xBC, 0xE0, 0x11, 0xFF, 0x09, 0x01, 0x01, 0x00, 0x81},
                 FrameType::FRAME_TYPE_IGNORED},
        BadFrame{"other_service",
                 {0x06, 0x10, 0x05, 0x30, 0x00, 0x11, 0x29, 0x00, 0xBC, 0xE0, 0x11, 0xFF, 0x09, 0x01, 0x01, 0x00, 0xC1},
                 FrameType::FRAME_TYPE_IGNORED},
        BadFrame{"connection_oriented",
                 {0x06, 0x10, 0x05, 0x30, 0x00, 0x11, 0x29, 0x00, 0xBC, 0xE0, 0x11, 0xFF, 0x09, 0x01, 0x01, 0x42, 0x81},
                 FrameType::FRAME_TYPE_IGNORED},
        BadFrame{"read_with_data",
                 {0x06, 0x10, 0x05, 0x30, 0x00, 0x11, 0x29, 0x00, 0xBC, 0xE0, 0x11, 0xFF, 0x09, 0x01, 0x01, 0x00, 0x01},
                 FrameType::FRAME_TYPE_IGNORED},
        BadFrame{"search_request", {0x06, 0x10, 0x02, 0x01, 0x00, 0x06}, FrameType::FRAME_TYPE_IGNORED},
        BadFrame{"short_busy", {0x06, 0x10, 0x05, 0x32, 0x00, 0x08, 0x06, 0x00}, FrameType::FRAME_TYPE_INVALID}),
    [](const ::testing::TestParamInfo<BadFrame> &info) { return info.param.name; });

TEST(KnxIp, DecodeBusyAndLost) {
  const Bytes busy{0x06, 0x10, 0x05, 0x32, 0x00, 0x0C, 0x06, 0x00, 0x00, 0x64, 0x00, 0x00};
  RoutingFrame out;
  ASSERT_EQ(knxip_decode(busy.data(), busy.size(), out), FrameType::FRAME_TYPE_BUSY);
  EXPECT_EQ(out.value, 100);
  const Bytes lost{0x06, 0x10, 0x05, 0x31, 0x00, 0x0A, 0x04, 0x00, 0x00, 0x05};
  ASSERT_EQ(knxip_decode(lost.data(), lost.size(), out), FrameType::FRAME_TYPE_LOST_MESSAGE);
  EXPECT_EQ(out.value, 5);
}

// Every prefix and every single-byte change of a valid frame must be handled without reading out of bounds;
// the sanitizer build of the unit tests catches a bad access.
TEST(KnxIp, DecodeDamagedFrames) {
  const Bytes valid{0x06, 0x10, 0x05, 0x30, 0x00, 0x13, 0x29, 0x00, 0xBC, 0xE0,
                    0x11, 0xFF, 0x0A, 0x03, 0x03, 0x00, 0x80, 0x0C, 0x33};
  RoutingFrame out;
  for (size_t len = 0; len < valid.size(); len++) {
    const Bytes prefix(valid.begin(), valid.begin() + len);
    EXPECT_NE(knxip_decode(prefix.data(), prefix.size(), out), FrameType::FRAME_TYPE_TELEGRAM) << len;
  }
  for (size_t pos = 0; pos < valid.size(); pos++) {
    for (int value = 0; value < 256; value++) {
      Bytes frame = valid;
      frame[pos] = static_cast<uint8_t>(value);
      if (knxip_decode(frame.data(), frame.size(), out) == FrameType::FRAME_TYPE_TELEGRAM) {
        EXPECT_LE(out.telegram.payload_len, MAX_PAYLOAD);
      }
    }
  }
}

struct DptCase {
  const char *name;
  Dpt dpt;
  float value;
  bool small;
  Bytes payload;
};

class KnxDpt : public ::testing::TestWithParam<DptCase> {};

TEST_P(KnxDpt, EncodeAndDecode) {
  const DptCase &param = GetParam();
  Telegram t;
  ASSERT_TRUE(dpt_encode(param.dpt, param.value, t));
  EXPECT_EQ(t.small_payload, param.small);
  EXPECT_EQ(Bytes(t.payload, t.payload + t.payload_len), param.payload);
  float value = NAN;
  ASSERT_TRUE(dpt_decode(param.dpt, t, value));
  // A scaled 8 bit type has steps of up to 360 / 255
  const float step = param.dpt == Dpt::DPT_5_001 || param.dpt == Dpt::DPT_5_003 ? 0.71f : 0.0f;
  EXPECT_NEAR(value, param.value, std::abs(param.value) * 0.005f + 0.005f + step);
}

INSTANTIATE_TEST_SUITE_P(Values, KnxDpt,
                         ::testing::Values(DptCase{"dpt1_on", Dpt::DPT_1, 1, true, {0x01}},
                                           DptCase{"dpt1_off", Dpt::DPT_1, 0, true, {0x00}},
                                           DptCase{"dpt2", Dpt::DPT_2, 3, true, {0x03}},
                                           DptCase{"dpt3", Dpt::DPT_3, 9, true, {0x09}},
                                           DptCase{"dpt5", Dpt::DPT_5, 200, false, {0xC8}},
                                           DptCase{"dpt5_percent_full", Dpt::DPT_5_001, 100, false, {0xFF}},
                                           DptCase{"dpt5_percent_half", Dpt::DPT_5_001, 50, false, {0x80}},
                                           DptCase{"dpt5_percent_one", Dpt::DPT_5_001, 1, false, {0x03}},
                                           DptCase{"dpt5_angle_half", Dpt::DPT_5_003, 180, false, {0x80}},
                                           DptCase{"dpt5_angle", Dpt::DPT_5_003, 360, false, {0xFF}},
                                           DptCase{"dpt6", Dpt::DPT_6, -2, false, {0xFE}},
                                           DptCase{"dpt7", Dpt::DPT_7, 3123, false, {0x0C, 0x33}},
                                           DptCase{"dpt8", Dpt::DPT_8, -2, false, {0xFF, 0xFE}},
                                           DptCase{"dpt9_21_5", Dpt::DPT_9, 21.5f, false, {0x0C, 0x33}},
                                           DptCase{"dpt9_21", Dpt::DPT_9, 21.0f, false, {0x0C, 0x1A}},
                                           DptCase{"dpt9_zero", Dpt::DPT_9, 0.0f, false, {0x00, 0x00}},
                                           DptCase{"dpt9_minus_1", Dpt::DPT_9, -1.0f, false, {0x87, 0x9C}},
                                           DptCase{"dpt9_minus_30", Dpt::DPT_9, -30.0f, false, {0x8A, 0x24}},
                                           DptCase{"dpt9_max", Dpt::DPT_9, 670433.28f, false, {0x7F, 0xFE}},
                                           DptCase{"dpt9_min", Dpt::DPT_9, -671088.64f, false, {0xF8, 0x00}},
                                           DptCase{"dpt12", Dpt::DPT_12, 65536, false, {0x00, 0x01, 0x00, 0x00}},
                                           DptCase{"dpt13", Dpt::DPT_13, -2, false, {0xFF, 0xFF, 0xFF, 0xFE}},
                                           DptCase{"dpt14", Dpt::DPT_14, 1.0f, false, {0x3F, 0x80, 0x00, 0x00}},
                                           DptCase{"dpt17", Dpt::DPT_17, 63, false, {0x3F}}),
                         [](const ::testing::TestParamInfo<DptCase> &info) { return info.param.name; });

TEST(KnxDpt, EncodeLimitsToRange) {
  Telegram t;
  ASSERT_TRUE(dpt_encode(Dpt::DPT_1, 5, t));
  EXPECT_EQ(t.payload[0], 1);
  ASSERT_TRUE(dpt_encode(Dpt::DPT_5, 300, t));
  EXPECT_EQ(t.payload[0], 0xFF);
  ASSERT_TRUE(dpt_encode(Dpt::DPT_5, -1, t));
  EXPECT_EQ(t.payload[0], 0x00);
  ASSERT_TRUE(dpt_encode(Dpt::DPT_6, -500, t));
  EXPECT_EQ(t.payload[0], 0x80);
  ASSERT_TRUE(dpt_encode(Dpt::DPT_12, 1e12f, t));
  EXPECT_EQ(Bytes(t.payload, t.payload + 4), (Bytes{0xFF, 0xFF, 0xFF, 0xFF}));
  ASSERT_TRUE(dpt_encode(Dpt::DPT_13, -1e12f, t));
  EXPECT_EQ(Bytes(t.payload, t.payload + 4), (Bytes{0x80, 0x00, 0x00, 0x00}));
  ASSERT_TRUE(dpt_encode(Dpt::DPT_9, 1e9f, t));
  EXPECT_EQ(Bytes(t.payload, t.payload + 2), (Bytes{0x7F, 0xFE}));
  EXPECT_FALSE(dpt_encode(Dpt::DPT_9, NAN, t));
}

TEST(KnxDpt, DecodeChecksLength) {
  Telegram t;
  float value = 0;
  ASSERT_TRUE(dpt_encode(Dpt::DPT_9, 21.5f, t));
  EXPECT_FALSE(dpt_decode(Dpt::DPT_1, t, value));
  EXPECT_FALSE(dpt_decode(Dpt::DPT_5, t, value));
  EXPECT_FALSE(dpt_decode(Dpt::DPT_14, t, value));
  // Same length, different type: cannot be detected
  EXPECT_TRUE(dpt_decode(Dpt::DPT_7, t, value));
  EXPECT_EQ(value, 3123.0f);
  ASSERT_TRUE(dpt_encode(Dpt::DPT_1, 1, t));
  EXPECT_FALSE(dpt_decode(Dpt::DPT_5, t, value));
  // One byte that is not a small payload is not DPT 1
  ASSERT_TRUE(dpt_encode(Dpt::DPT_5, 1, t));
  EXPECT_FALSE(dpt_decode(Dpt::DPT_1, t, value));
}

TEST(KnxDpt, Dpt9InvalidMarker) {
  Telegram t;
  t.payload_len = 2;
  t.payload[0] = 0x7F;
  t.payload[1] = 0xFF;
  float value = 0;
  EXPECT_TRUE(dpt_matches(Dpt::DPT_9, t));
  EXPECT_FALSE(dpt_decode(Dpt::DPT_9, t, value));
}

}  // namespace esphome::knx::testing
