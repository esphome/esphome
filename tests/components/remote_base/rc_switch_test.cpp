#include <gtest/gtest.h>

#include "esphome/components/remote_base/rc_switch_protocol.h"

namespace esphome::remote_base::testing {

namespace {

// A remote whose sync is only a space: sync [0, 3], zero [1, 3], one [3, 1] at 200 us
constexpr RCSwitchBase SPACE_SYNC{0, 600, 200, 600, 600, 200, false};
constexpr uint64_t CODE = 0b1010001101000111100101101001011000000001000000000010001110010111ULL;

// What the receiver captured for CODE: the sync space, then 65 bits; the decoder stops after 64
const RawTimings CAPTURE{
    -600, 600,  -200, 200,  -600, 600,  -200, 200,  -600, 200,  -600, 200,  -600, 600,  -200, 600,  -200, 200,  -600,
    600,  -200, 200,  -600, 200,  -600, 200,  -600, 600,  -200, 600,  -200, 600,  -200, 600,  -200, 200,  -600, 200,
    -600, 600,  -200, 200,  -600, 600,  -200, 600,  -200, 200,  -600, 600,  -200, 200,  -600, 200,  -600, 600,  -200,
    200,  -600, 600,  -200, 600,  -200, 200,  -600, 200,  -600, 200,  -600, 200,  -600, 200,  -600, 200,  -600, 200,
    -600, 200,  -600, 600,  -200, 200,  -600, 200,  -600, 200,  -600, 200,  -600, 200,  -600, 200,  -600, 200,  -600,
    200,  -600, 200,  -600, 200,  -600, 600,  -200, 200,  -600, 200,  -600, 200,  -600, 600,  -200, 600,  -200, 600,
    -200, 200,  -600, 200,  -600, 600,  -200, 200,  -600, 600,  -200, 600,  -200, 600,  -200, 600,  -200};

}  // namespace

TEST(RCSwitchTest, DecodesAfterASpaceOnlySync) {
  RemoteReceiveData src(CAPTURE, 25, TOLERANCE_MODE_PERCENTAGE);
  uint64_t code;
  uint8_t nbits;
  ASSERT_TRUE(SPACE_SYNC.decode(src, &code, &nbits));
  EXPECT_EQ(nbits, 64);
  EXPECT_EQ(code, CODE);
}

TEST(RCSwitchTest, DecodesWithoutTheSpaceOnlySync) {
  const RawTimings no_sync(CAPTURE.begin() + 1, CAPTURE.end());
  RemoteReceiveData src(no_sync, 25, TOLERANCE_MODE_PERCENTAGE);
  uint64_t code;
  uint8_t nbits;
  ASSERT_TRUE(SPACE_SYNC.decode(src, &code, &nbits));
  EXPECT_EQ(nbits, 64);
  EXPECT_EQ(code, CODE);
}

TEST(RCSwitchTest, EncodeDecodeRoundTripsWithAMarkSync) {
  // Protocol 1: sync [1, 31], zero [1, 3], one [3, 1] at 350 us
  constexpr RCSwitchBase protocol{350, 10850, 350, 1050, 1050, 350, false};
  RemoteTransmitData tx;
  protocol.transmit(&tx, 0xABCDE, 20);
  RemoteReceiveData src(tx.get_data(), 25, TOLERANCE_MODE_PERCENTAGE);
  uint64_t code;
  uint8_t nbits;
  ASSERT_TRUE(protocol.decode(src, &code, &nbits));
  EXPECT_EQ(nbits, 20);
  EXPECT_EQ(code, 0xABCDEu);
}

}  // namespace esphome::remote_base::testing
