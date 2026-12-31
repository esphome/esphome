#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/ble_hci_uart/h4_parser.h"

namespace esphome::ble_hci_uart::testing {

static std::vector<size_t> feed(H4Parser &parser, const std::vector<uint8_t> &bytes) {
  std::vector<size_t> packets;
  for (uint8_t byte : bytes) {
    if (size_t len = parser.feed(byte))
      packets.push_back(len);
  }
  return packets;
}

TEST(H4Parser, EventAndAcl) {
  H4Parser parser;
  EXPECT_EQ(feed(parser, {0x04, 0x0E, 0x01, 0xAA, 0x02, 0x40, 0x00, 0x02, 0x00, 0xBB, 0xCC}),
            (std::vector<size_t>{4, 7}));
  EXPECT_FALSE(parser.partial());
}

TEST(H4Parser, EmptyEvent) {
  H4Parser parser;
  EXPECT_EQ(feed(parser, {0x04, 0x10, 0x00}), (std::vector<size_t>{3}));
}

TEST(H4Parser, SkipsNoiseAndOversizedPackets) {
  H4Parser parser;
  EXPECT_EQ(feed(parser, {0x00, 0xFF, 0x04, 0x10, 0x00}), (std::vector<size_t>{3}));
}

TEST(H4Parser, SkipsPayloadOfOversizedPacket) {
  H4Parser parser;
  // ACL with 1025 bytes of payload that starts like the answer to a Reset
  std::vector<uint8_t> bytes{0x02, 0x40, 0x00, 0x01, 0x04, 0x04, 0x0E, 0x04, 0x01, 0x03, 0x0C, 0x00};
  bytes.resize(5 + 1025, 0x00);
  EXPECT_EQ(feed(parser, bytes), (std::vector<size_t>{}));
  EXPECT_FALSE(parser.partial());
  EXPECT_EQ(feed(parser, {0x04, 0x10, 0x00}), (std::vector<size_t>{3}));
}

TEST(H4Parser, ResetDropsPartialPacket) {
  H4Parser parser;
  feed(parser, {0x04, 0x0E, 0x05, 0x01});
  EXPECT_TRUE(parser.partial());
  parser.reset();
  EXPECT_EQ(feed(parser, {0x04, 0x10, 0x00}), (std::vector<size_t>{3}));
}

TEST(H4Parser, ResetRecoversFromStaleAdvertisingTail) {
  H4Parser parser;
  // The tail of an advertising report (flags, then manufacturer data) reads as an ACL header of 65306 bytes,
  // which swallows the Command Complete for the Reset
  const std::vector<uint8_t> reset_complete{0x04, 0x0E, 0x04, 0x01, 0x03, 0x0C, 0x00};
  EXPECT_EQ(feed(parser, {0x02, 0x01, 0x06, 0x1A, 0xFF}), (std::vector<size_t>{}));
  EXPECT_EQ(feed(parser, reset_complete), (std::vector<size_t>{}));
  EXPECT_TRUE(parser.partial());
  parser.reset();
  EXPECT_EQ(feed(parser, reset_complete), (std::vector<size_t>{7}));
}

}  // namespace esphome::ble_hci_uart::testing
