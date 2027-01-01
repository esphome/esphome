#include <gtest/gtest.h>

#include "esphome/components/remote_base/rc_switch_protocol.h"

namespace esphome::remote_base::testing {

namespace {

// A remote whose sync is only a space: sync [0, 3], zero [1, 3], one [3, 1] at 200 us
constexpr RCSwitchBase SPACE_SYNC{0, 600, 200, 600, 600, 200, false};
constexpr uint64_t CODE = 0b1010001101000111100101101001011000000001000000000010001110010111ULL;

// What the receiver captured for CODE: the sync space, then 65 bits; the decoder stops after 64
// clang-format off
const RawTimings CAPTURE{
    -600,  // sync
    600, -200, 200, -600, 600, -200, 200, -600, 200, -600, 200, -600, 600, -200, 600, -200,  // 10100011
    200, -600, 600, -200, 200, -600, 200, -600, 200, -600, 600, -200, 600, -200, 600, -200,  // 01000111
    600, -200, 200, -600, 200, -600, 600, -200, 200, -600, 600, -200, 600, -200, 200, -600,  // 10010110
    600, -200, 200, -600, 200, -600, 600, -200, 200, -600, 600, -200, 600, -200, 200, -600,  // 10010110
    200, -600, 200, -600, 200, -600, 200, -600, 200, -600, 200, -600, 200, -600, 600, -200,  // 00000001
    200, -600, 200, -600, 200, -600, 200, -600, 200, -600, 200, -600, 200, -600, 200, -600,  // 00000000
    200, -600, 200, -600, 600, -200, 200, -600, 200, -600, 200, -600, 600, -200, 600, -200,  // 00100011
    600, -200, 200, -600, 200, -600, 600, -200, 200, -600, 600, -200, 600, -200, 600, -200,  // 10010111
    600, -200,  // 1
};
// clang-format on

struct Decoded {
  bool ok;
  uint64_t code;
  uint8_t nbits;
};

Decoded decode(const RCSwitchBase &protocol, const RawTimings &timings) {
  RemoteReceiveData src(timings, 25, TOLERANCE_MODE_PERCENTAGE);
  Decoded out{};
  out.ok = protocol.decode(src, &out.code, &out.nbits);
  return out;
}

}  // namespace

// With the sync space (the reported failure) and without it
TEST(RCSwitchTest, DecodesASpaceOnlySyncCapture) {
  for (size_t skip : {0, 1}) {
    const Decoded decoded = decode(SPACE_SYNC, RawTimings(CAPTURE.begin() + skip, CAPTURE.end()));
    EXPECT_TRUE(decoded.ok) << "skip " << skip;
    EXPECT_EQ(decoded.nbits, 64) << "skip " << skip;
    EXPECT_EQ(decoded.code, CODE) << "skip " << skip;
  }
}

TEST(RCSwitchTest, EncodeDecodeRoundTripsWithAMarkSync) {
  // Protocol 1: sync [1, 31], zero [1, 3], one [3, 1] at 350 us
  constexpr RCSwitchBase protocol{350, 10850, 350, 1050, 1050, 350, false};
  RemoteTransmitData tx;
  protocol.transmit(&tx, 0xABCDE, 20);
  const Decoded decoded = decode(protocol, tx.get_data());
  EXPECT_TRUE(decoded.ok);
  EXPECT_EQ(decoded.nbits, 20);
  EXPECT_EQ(decoded.code, 0xABCDEu);
}

TEST(RCSwitchTest, EncodeDecodeRoundTripsInverted) {
  // Protocol 6: sync [23, 1], zero [1, 2], one [2, 1] at 450 us, inverted
  constexpr RCSwitchBase protocol{10350, 450, 450, 900, 900, 450, true};
  RemoteTransmitData tx;
  protocol.transmit(&tx, 0xABCDE, 20);
  // A receiver does not see the leading space, which is the idle level
  const RawTimings &sent = tx.get_data();
  const Decoded decoded = decode(protocol, RawTimings(sent.begin() + 1, sent.end()));
  EXPECT_TRUE(decoded.ok);
  EXPECT_EQ(decoded.nbits, 20);
  EXPECT_EQ(decoded.code, 0xABCDEu);
}

}  // namespace esphome::remote_base::testing
