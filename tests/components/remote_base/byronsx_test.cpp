#include <gtest/gtest.h>
#include "esphome/components/remote_base/byronsx_protocol.h"

namespace esphome::remote_base::testing {

namespace {

constexpr int32_t T = 333;

RawTimings encode(uint8_t address, uint8_t command) {
  RemoteTransmitData tx;
  ByronSXProtocol().encode(&tx, ByronSXData{.address = address, .command = command});
  return tx.get_data();
}

optional<ByronSXData> decode(const RawTimings &timings) {
  return ByronSXProtocol().decode(RemoteReceiveData(timings, 25, TOLERANCE_MODE_PERCENTAGE));
}

// The start mark, then 8 address bits and 4 command bits, most significant first, then the closing space
RawTimings frame_timings(uint8_t address, uint8_t command) {
  RawTimings out{T};
  const uint32_t bits = (uint32_t(address) << 4) | command;
  for (int bit = 11; bit >= 0; bit--) {
    if ((bits >> bit) & 1) {
      out.insert(out.end(), {-2 * T, T});
    } else {
      out.insert(out.end(), {-T, 2 * T});
    }
  }
  out.push_back(-17 * T);
  return out;
}

}  // namespace

TEST(ByronSXProtocolTest, EncodesKnownFrame) { EXPECT_EQ(encode(0x4F, 0x2), frame_timings(0x4F, 0x2)); }

TEST(ByronSXProtocolTest, DecodesKnownFrame) {
  auto decoded = decode(frame_timings(0x4F, 0x2));
  ASSERT_TRUE(decoded.has_value());
  if (!decoded.has_value()) {
    return;
  }
  EXPECT_EQ(decoded->address, 0x4F);
  EXPECT_EQ(decoded->command, 0x2);
}

// 0x10 is the default command (match any); it must not change the address that is sent
TEST(ByronSXProtocolTest, DefaultCommandKeepsAddress) {
  EXPECT_EQ(encode(0x4E, 0x10), frame_timings(0x4E, 0x0));
  auto decoded = decode(encode(0x4E, 0x10));
  ASSERT_TRUE(decoded.has_value());
  if (!decoded.has_value()) {
    return;
  }
  EXPECT_EQ(decoded->address, 0x4E);
}

TEST(ByronSXProtocolTest, RoundTrips) {
  for (const uint8_t address : {0x00, 0x12, 0x4E, 0x4F, 0xFF}) {
    for (const uint8_t command : {0x1, 0x2, 0x3, 0x5, 0x6, 0x9, 0xD, 0xE}) {
      auto decoded = decode(encode(address, command));
      ASSERT_TRUE(decoded.has_value()) << int(address) << "/" << int(command);
      if (!decoded.has_value()) {
        return;
      }
      EXPECT_EQ(decoded->address, address);
      EXPECT_EQ(decoded->command, command);
    }
  }
}

}  // namespace esphome::remote_base::testing
