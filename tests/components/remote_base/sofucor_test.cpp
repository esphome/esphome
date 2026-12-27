#include <gtest/gtest.h>
#include "esphome/components/remote_base/sofucor_protocol.h"

namespace esphome::remote_base::testing {

namespace {

RawTimings frame(uint32_t value) {
  RawTimings timings{4500, -4500};
  for (int bit = 31; bit >= 0; bit--) {
    timings.push_back(560);
    timings.push_back((value >> bit) & 1 ? -1680 : -560);
  }
  timings.insert(timings.end(), {560, -9000});
  return timings;
}

optional<SofucorData> decode(const RawTimings &timings) {
  return SofucorProtocol().decode(RemoteReceiveData(timings, 25, TOLERANCE_MODE_PERCENTAGE));
}

}  // namespace

TEST(SofucorProtocolTest, EncodesAndDecodesFrame) {
  const SofucorData data{.address = 0xABCD, .command = 0x56};
  const RawTimings expected = frame(0xABCD56A9);
  RemoteTransmitData tx;
  SofucorProtocol().encode(&tx, data);
  EXPECT_EQ(tx.get_carrier_frequency(), 0u);
  EXPECT_EQ(tx.get_data(), expected);

  auto decoded = decode(expected);
  ASSERT_TRUE(decoded.has_value());
  if (decoded.has_value())
    EXPECT_EQ(*decoded, data);
}

TEST(SofucorProtocolTest, AcceptsMissingInitialMarkAndRetriesAfterPartialFrame) {
  const RawTimings complete = frame(0x123456A9);
  RawTimings without_mark(complete.begin() + 1, complete.end());
  auto decoded = decode(without_mark);
  ASSERT_TRUE(decoded.has_value());
  if (decoded.has_value())
    EXPECT_EQ(*decoded, (SofucorData{.address = 0x1234, .command = 0x56}));

  RawTimings partial{4500, -4500, 560, -560};
  partial.insert(partial.end(), complete.begin(), complete.end());
  decoded = decode(partial);
  ASSERT_TRUE(decoded.has_value());
  if (decoded.has_value())
    EXPECT_EQ(*decoded, (SofucorData{.address = 0x1234, .command = 0x56}));
}

TEST(SofucorProtocolTest, RejectsInvalidAndTruncatedFrames) {
  EXPECT_FALSE(decode(frame(0x123456AA)).has_value());
  RawTimings truncated = frame(0x123456A9);
  truncated.resize(12);
  EXPECT_FALSE(decode(truncated).has_value());
  EXPECT_FALSE(decode({}).has_value());
}

}  // namespace esphome::remote_base::testing
