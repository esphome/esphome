#ifdef USE_HOST
#include "fake_device.h"

namespace esphome::homematicip::testing {

TEST(HomematicIPFrame, DecodesWhatItEncoded) {
  const Bytes payload{0x86, 0x01, 0x02, 0x04, 0xC8};
  const Frame sent =
      Frame::encrypted(ACCESS_POINT, DEVICE, Content::CONTENT_APPLICATION, payload, 0xA0000001, NETWORK_KEY);
  Frame received;
  ASSERT_TRUE(received.decode(to_packet(sent)));
  EXPECT_TRUE(received.is_encrypted());
  EXPECT_FALSE(received.is_acknowledgement());
  EXPECT_EQ(received.source(), ACCESS_POINT);
  EXPECT_EQ(received.destination(), DEVICE);
  EXPECT_EQ(received.counter(), 0xA0000001);
  EXPECT_FALSE(std::ranges::equal(received.payload(), payload));
  ASSERT_TRUE(received.decrypt(NETWORK_KEY));
  EXPECT_TRUE(std::ranges::equal(received.payload(), payload));
}

// Scrambled, encrypted and made up with another implementation: a press of button 1 with the counter 1000
TEST(HomematicIPFrame, DecryptsAKnownFrame) {
  const Bytes packet{0x66, 0x42, 0x90, 0x09, 0xA6, 0xA3, 0x6D, 0x7D, 0x0F, 0xEB, 0xC7,
                     0xA0, 0x94, 0x3D, 0x90, 0xF8, 0x01, 0x11, 0x8D, 0x36, 0x5D};
  Frame frame;
  ASSERT_TRUE(frame.decode(packet));
  EXPECT_EQ(frame.source(), 0x654321u);
  EXPECT_EQ(frame.destination(), 0x123456u);
  EXPECT_EQ(frame.counter(), 1000u);
  ASSERT_TRUE(frame.decrypt(NETWORK_KEY));
  const Bytes payload{0x88, 0x07, 0x01, 0x05};
  EXPECT_TRUE(std::ranges::equal(frame.payload(), payload));
  const Frame sent = Frame::encrypted(0x654321, 0x123456, Content::CONTENT_APPLICATION, payload, 1000, NETWORK_KEY);
  EXPECT_EQ(to_packet(sent), packet);
}

TEST(HomematicIPFrame, EveryChangedByteIsNoticed) {
  const Bytes packet =
      to_packet(Frame::encrypted(DEVICE, ACCESS_POINT, Content::CONTENT_APPLICATION, Bytes{1, 2, 3}, 7, NETWORK_KEY));
  for (size_t i = 0; i < packet.size(); i++) {
    Bytes changed = packet;
    changed[i] ^= 0x10;
    Frame frame;
    EXPECT_FALSE(frame.decode(changed) && frame.is_encrypted() && frame.decrypt(NETWORK_KEY)) << "byte " << i;
  }
}

TEST(HomematicIPFrame, RejectsWrongSizesAndRoutedFrames) {
  Frame frame;
  EXPECT_FALSE(frame.decode({}));
  EXPECT_FALSE(frame.decode(Bytes(5)));
  EXPECT_FALSE(frame.decode(Bytes(Frame::MAX_SIZE + 1)));
  Bytes packet = to_packet(Frame::plain(DEVICE, ACCESS_POINT, Content::CONTENT_NETWORK_MANAGEMENT, Bytes{1, 2, 3}));
  EXPECT_TRUE(frame.decode(packet));
  packet[1] ^= 0x18;  // The routing flags; the scrambling changes the bytes after it, but not their number
  EXPECT_FALSE(frame.decode(packet));
}

// All as recorded, from a light switch, a thermostat and a shutter
TEST(HomematicIPStatus, FindsTheValues) {
  const auto find = [](const Bytes &message, uint8_t type, uint8_t channel) {
    const auto value = Status{message, {}, false}.find(type, channel);
    return Bytes(value.begin(), value.end());
  };
  const Bytes light{0x85, 1, 0x02, 0x80, 8, 3, 0x42, 4, 0x40};
  EXPECT_EQ(find(light, 8, 3), Bytes{0x42});
  EXPECT_EQ(find(light, 8, 4), Bytes{0x40});
  EXPECT_EQ(find(light, 8, 5), Bytes{});
  EXPECT_EQ(find(light, 4, 3), Bytes{});
  const Bytes shutter{0x05, 1, 0x21, 0x40, 4, 0x15, 0x8C, 0, 0xA7};
  EXPECT_EQ(find(shutter, 0x15, 4), (Bytes{0x8C, 0, 0xA7}));
  EXPECT_EQ(find(shutter, 4, 0x15), Bytes{});
  const Bytes thermostat{0x85, 1, 0, 0x80, 1, 1, 0, 0xDB, 0x33, 4, 1, 0x6E, 0x20, 0, 13, 1, 0, 13, 8, 1};
  EXPECT_EQ(find(thermostat, 1, 1), (Bytes{0, 0xDB, 0x33}));
  EXPECT_EQ(find(thermostat, 4, 1), (Bytes{0x6E, 0x20, 0}));
  EXPECT_EQ(find(thermostat, 13, 1), Bytes{0});
  EXPECT_EQ(find(thermostat, 13, 8), Bytes{1});
  const Bytes power{0x85, 1, 0, 0x80, 9, 7, 0, 1, 0x1B, 0x0E, 0x3F, 0, 0xA7, 0x8C, 0x0F, 0xFE};
  EXPECT_EQ(find(power, 9, 7).size(), 10u);
  // The size of type 6 is not known, so what follows is not either
  const Bytes unknown{0x85, 1, 0, 0x80, 0, 0, 1, 4, 6, 0, 0, 0x16, 0, 7, 0, 0};
  EXPECT_EQ(find(unknown, 0, 0), (Bytes{1, 4}));
  EXPECT_EQ(find(unknown, 6, 0), Bytes{});
  EXPECT_EQ(find(unknown, 0, 7), Bytes{});
  EXPECT_EQ(find({0x85, 1, 0, 0x80, 200, 1, 1}, 200, 1), Bytes{});
  // Cut off, without reading what is behind it
  for (const Bytes &whole : {light, shutter, thermostat, power}) {
    for (size_t size = 0; size < whole.size(); size++) {
      const Bytes part(whole.begin(), whole.begin() + size);
      for (uint8_t type = 0; type < 22; type++) {
        for (uint8_t channel = 0; channel < 9; channel++) {
          const Bytes value = find(part, type, channel);
          EXPECT_TRUE(value.empty() || value == find(whole, type, channel));
        }
      }
    }
  }
}

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
