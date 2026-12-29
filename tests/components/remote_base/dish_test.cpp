#include <gtest/gtest.h>
#include "esphome/components/remote_base/dish_protocol.h"

namespace esphome::remote_base::testing {

namespace {

optional<DishData> decode(const RawTimings &timings) {
  return DishProtocol().decode(RemoteReceiveData(timings, 25, TOLERANCE_MODE_PERCENTAGE));
}

// One frame as a receiver records it: the header, 16 bits (6 command bits, 4 address bits, 6 zero bits), the
// closing mark and the idle space
RawTimings single_frame(uint8_t address, uint8_t command) {
  RawTimings out{400, -6100};
  auto push_bit = [&out](bool one) {
    out.push_back(400);
    out.push_back(one ? -1700 : -2800);
  };
  for (int bit = 5; bit >= 0; bit--) {
    push_bit((command >> bit) & 1);
  }
  for (int bit = 0; bit < 4; bit++) {
    push_bit(((address - 1) >> bit) & 1);
  }
  for (int bit = 0; bit < 6; bit++) {
    push_bit(false);
  }
  out.push_back(400);
  out.push_back(-10000);
  return out;
}

}  // namespace

TEST(DishProtocolTest, DecodesASingleFrame) {
  auto decoded = decode(single_frame(3, 0x2A));
  ASSERT_TRUE(decoded.has_value());
  if (!decoded.has_value()) {
    return;
  }
  EXPECT_EQ(decoded->address, 3);
  EXPECT_EQ(decoded->command, 0x2A);
}

TEST(DishProtocolTest, RoundTrips) {
  for (const uint8_t address : {1, 2, 9, 16}) {
    for (const uint8_t command : {0, 1, 0x10, 0x2A, 63}) {
      const DishData data{.address = address, .command = command};
      RemoteTransmitData tx;
      DishProtocol().encode(&tx, data);
      auto decoded = decode(tx.get_data());
      ASSERT_TRUE(decoded.has_value()) << int(address) << "/" << int(command);
      if (!decoded.has_value()) {
        return;
      }
      EXPECT_EQ(*decoded, data);
    }
  }
}

}  // namespace esphome::remote_base::testing
