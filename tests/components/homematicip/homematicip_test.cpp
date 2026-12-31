#ifdef USE_HOST
#include "common.h"

#include <numeric>

#include "esphome/components/homematicip/pairing.h"
#include "esphome/components/homematicip/status.h"

namespace esphome::homematicip::testing {

// Made up and encrypted with Python cryptography: a press of button 1 with the counter 1800000000
TEST(HomematicIPFrame, DecryptsAKnownFrame) {
  const Bytes packet{0x66, 0x42, 0x90, 0x09, 0xA6, 0xA3, 0x6D, 0x7D, 0x0F, 0x80, 0x15,
                     0x23, 0xFF, 0x22, 0x00, 0x91, 0x15, 0x6C, 0x72, 0xF5, 0xF1};
  Frame frame;
  ASSERT_TRUE(frame.decode(packet));
  EXPECT_EQ(frame.source(), 0x654321u);
  EXPECT_EQ(frame.destination(), 0x123456u);
  EXPECT_EQ(frame.counter(), 1800000000u);
  EXPECT_FALSE(frame.acknowledges());
  ASSERT_TRUE(frame.decrypt(NETWORK_KEY));
  const Bytes payload{0x88, 0x07, 0x01, 0x05};
  EXPECT_TRUE(std::ranges::equal(frame.payload(), payload));
  const Frame sent =
      Frame::encrypted(0x654321, 0x123456, Content::CONTENT_APPLICATION, payload, 1800000000, NETWORK_KEY);
  EXPECT_EQ(to_packet(sent), packet);
  EXPECT_EQ(to_packet(Frame::acknowledgement(sent)), (Bytes{0x13, 0xAC, 0xA9, 0x97, 0x47, 0x15}));
}

// The same frame when it also acknowledges another one, which is not part of the encryption
TEST(HomematicIPFrame, CanAcknowledgeAnotherOne) {
  Frame frame;
  ASSERT_TRUE(frame.decode(Bytes{0x66, 0x43, 0x91, 0x08, 0xA7, 0xA2, 0x6C, 0x7C, 0x0E, 0x81, 0x14,
                                 0x22, 0xFE, 0x23, 0x01, 0x90, 0x14, 0x6D, 0x73, 0xF4, 0xF0}));
  EXPECT_TRUE(frame.acknowledges());
  EXPECT_TRUE(frame.decrypt(NETWORK_KEY));
}

// Fragments, routed frames, those with a longer integrity code, and those without a payload
TEST(HomematicIPFrame, RefusesOtherFrames) {
  const auto make_packet = [](uint8_t control, uint8_t flags, size_t size) {
    Bytes frame{control, flags, 0x8E, 1, 2, 3, 4, 5, 6, 7};
    frame.resize(size, 0xFF);
    Bytes packet(size);
    packet[0] = frame[0] ^ 0x76;
    for (size_t i = 1; i + 1 < size; i++)
      packet[i] = frame[i] ^ static_cast<uint8_t>(packet[i - 1] + 0xDC);
    packet.back() = frame.back() ^ frame[1];
    return packet;
  };
  Frame frame;
  // The header has 9 bytes, or 17 if encrypted. At least one byte of payload follows.
  EXPECT_TRUE(frame.decode(make_packet(1, 0, 10)));
  EXPECT_EQ(frame.content(), Content::CONTENT_NETWORK_MANAGEMENT);
  EXPECT_TRUE(frame.decode(make_packet(0x10, 0, 18)));
  for (const uint8_t control : {0x40, 0x80, 0x20, 0x30})
    EXPECT_FALSE(frame.decode(make_packet(control, 0, 18))) << int(control);
  for (const uint8_t flags : {0x08, 0x10, 0x20, 0x40})
    EXPECT_FALSE(frame.decode(make_packet(0, flags, 18))) << int(flags);
  EXPECT_FALSE(frame.decode(make_packet(0, 0, 9)));
  EXPECT_FALSE(frame.decode(make_packet(0x10, 0, 17)));
  EXPECT_FALSE(frame.decode(make_packet(0x10, 0, 16)));
  EXPECT_FALSE(frame.decrypt(NETWORK_KEY));  // Too short for that
  EXPECT_FALSE(frame.decode(make_packet(0, 0, 62)));
  EXPECT_FALSE(frame.decode({}));
}

TEST(HomematicIPFrame, EveryChangedByteIsNoticed) {
  const Bytes packet =
      to_packet(Frame::encrypted(DEVICE, ACCESS_POINT, Content::CONTENT_APPLICATION, Bytes{1, 2, 3}, 7, NETWORK_KEY));
  for (size_t i = 0; i < packet.size(); i++) {
    Bytes changed = packet;
    changed[i] ^= 0x10;
    Frame frame;
    EXPECT_FALSE(frame.decode(changed) && frame.decrypt(NETWORK_KEY)) << "byte " << i;
  }
}

// Its addresses are where other frames have their flags
TEST(HomematicIPFrame, AnAcknowledgementHasOnlyAddresses) {
  const Frame acknowledged = Frame::plain(0x7FFFFF, ACCESS_POINT, Content::CONTENT_APPLICATION, Bytes{1});
  Frame frame;
  ASSERT_TRUE(frame.decode(to_packet(Frame::acknowledgement(acknowledged))));
  EXPECT_TRUE(frame.is_acknowledgement());
  EXPECT_EQ(frame.source(), ACCESS_POINT);
  EXPECT_EQ(frame.destination(), 0x7FFFFFu);
  EXPECT_FALSE(frame.is_encrypted());
  EXPECT_FALSE(frame.acknowledges());
  EXPECT_FALSE(frame.decrypt(NETWORK_KEY));
  EXPECT_TRUE(frame.payload().empty());
}

TEST(HomematicIPFrame, APlainFrameIsNotDecrypted) {
  const Bytes payload(20, 7);
  Frame frame = Frame::plain(DEVICE, ACCESS_POINT, Content::CONTENT_NETWORK_MANAGEMENT, payload);
  EXPECT_FALSE(frame.decrypt(NETWORK_KEY));
  EXPECT_TRUE(std::ranges::equal(frame.payload(), payload));
}

TEST(HomematicIPFrame, HandlesNoFrameAndNoPayload) {
  Frame frame;
  EXPECT_TRUE(to_packet(frame).empty());
  EXPECT_TRUE(frame.payload().empty());
  EXPECT_FALSE(frame.decrypt(NETWORK_KEY));
  Frame empty = Frame::encrypted(DEVICE, ACCESS_POINT, Content::CONTENT_NETWORK_MANAGEMENT, {}, 1, NETWORK_KEY);
  EXPECT_FALSE(empty.decrypt(NETWORK_KEY));
  EXPECT_TRUE(to_packet(empty).empty());
  EXPECT_TRUE(to_packet(Frame::plain(DEVICE, ACCESS_POINT, Content::CONTENT_APPLICATION, {})).empty());
}

TEST(HomematicIPFrame, RefusesAPayloadThatDoesNotFit) {
  Bytes payload(52);
  std::iota(payload.begin(), payload.end(), 0);
  const auto make_plain = [&payload] {
    return to_packet(Frame::plain(DEVICE, ACCESS_POINT, Content::CONTENT_APPLICATION, payload));
  };
  const auto make_encrypted = [&payload] {
    return to_packet(Frame::encrypted(DEVICE, ACCESS_POINT, Content::CONTENT_APPLICATION, payload, 1, NETWORK_KEY));
  };
  Frame frame;
  ASSERT_TRUE(frame.decode(make_plain()));
  EXPECT_TRUE(std::ranges::equal(frame.payload(), payload));
  payload.resize(53);
  EXPECT_TRUE(make_plain().empty());
  payload.resize(45);
  EXPECT_TRUE(make_encrypted().empty());
  payload.resize(44);
  ASSERT_TRUE(frame.decode(make_encrypted()));
  ASSERT_TRUE(frame.decrypt(NETWORK_KEY));
  EXPECT_TRUE(std::ranges::equal(frame.payload(), payload));
}

// As recorded, except for the sequence numbers, from a light switch, a shutter, a thermostat, a window contact and a
// floor heating actuator
TEST(HomematicIPStatus, FindsTheValues) {
  const auto find = [](const Bytes &message, uint8_t type, uint8_t channel) {
    const auto value = find_value(message, type, channel);
    return Bytes(value.begin(), value.end());
  };
  const Bytes light{0x85, 1, 0x02, 0x80, 8, 3, 0x42, 4, 0x40};  // All values have type 8
  EXPECT_EQ(find(light, 8, 3), Bytes{0x42});
  EXPECT_EQ(find(light, 8, 4), Bytes{0x40});
  EXPECT_EQ(find(light, 8, 2), Bytes{});
  EXPECT_EQ(find(light, 4, 3), Bytes{});
  const Bytes shutter{0x05, 1, 0x21, 0x40, 4, 0x15, 0x8C, 0, 0xA7};  // All values have channel 4
  EXPECT_EQ(find(shutter, 0x15, 4), (Bytes{0x8C, 0, 0xA7}));
  EXPECT_EQ(find(shutter, 4, 0x15), Bytes{});
  // From here on, each value has its own type and channel
  const Bytes thermostat{0x85, 1, 0, 0x80, 1, 1, 0, 0xDB, 0x33, 4, 1, 0x6E, 0x20, 0, 13, 1, 0, 13, 8, 1};
  EXPECT_EQ(find(thermostat, 1, 1), (Bytes{0, 0xDB, 0x33}));
  EXPECT_EQ(find(thermostat, 4, 1), (Bytes{0x6E, 0x20, 0}));
  EXPECT_EQ(find(thermostat, 13, 1), Bytes{0});
  EXPECT_EQ(find(thermostat, 13, 8), Bytes{1});
  const Bytes power{0x85, 1, 0, 0x80, 9, 7, 0, 1, 0x1B, 0x0E, 0x3F, 0, 0xA7, 0x8C, 0x0F, 0xFE};
  EXPECT_EQ(find(power, 9, 7).size(), 10u);
  const Bytes contact{0x05, 1, 0, 0x80, 2, 1, 0xC8, 3, 0, 0x1B, 6, 0, 0};
  EXPECT_EQ(find(contact, 2, 1), Bytes{0xC8});
  EXPECT_EQ(find(contact, 3, 0), Bytes{0x1B});
  const Bytes valves{0x85, 7, 0, 0x80, 2, 1, 0, 6, 1, 0x80, 6, 2, 0x60};
  EXPECT_EQ(find(valves, 2, 1), Bytes{0});
  EXPECT_EQ(find(valves, 6, 2), Bytes{0x60});
  // The size of type 22 is not known, so what follows is not either
  const Bytes unknown{0x85, 1, 0, 0x80, 0, 0, 1, 4, 6, 0, 0, 0x16, 0, 7, 0, 0};
  EXPECT_EQ(find(unknown, 0, 0), (Bytes{1, 4}));
  EXPECT_EQ(find(unknown, 6, 0), Bytes{0});
  EXPECT_EQ(find(unknown, 22, 0), Bytes{});
  // Format 3 is not defined
  EXPECT_EQ(find({0x85, 1, 0x03, 0x80, 8, 3, 0x42}, 8, 3), Bytes{});
  // Made up, with a known one behind it
  EXPECT_EQ(find({0x85, 1, 0, 0x80, 23, 0, 8, 3, 0xC8}, 8, 3), Bytes{});
  // Cut off, without reading what is behind it
  for (const Bytes &whole : {light, shutter, thermostat, power, contact, valves}) {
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

static const std::string CODE = "XX01SG3014F711A000000000000001DLK00112233445566778899AABBCCDDEEFF";

TEST(HomematicIPPairing, ReadsTheCodeOnTheLabel) {
  const auto label = Label::parse(CODE);
  ASSERT_TRUE(label.has_value());
  EXPECT_EQ(label->sgtin, (Sgtin{0x30, 0x14, 0xF7, 0x11, 0xA0, 0, 0, 0, 0, 0, 0, 1}));
  EXPECT_EQ(label->key,
            (Key{0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF}));
  EXPECT_TRUE(Label::parse(CODE + "\n").has_value());
  for (size_t i = 4; i < CODE.size(); i++) {
    std::string wrong = CODE;
    wrong[i] = 'X';
    EXPECT_FALSE(Label::parse(wrong).has_value()) << i;
    EXPECT_FALSE(Label::parse(CODE.substr(0, i)).has_value()) << i;
  }
}

// The number of the device from byte 1, its model from 15, its firmware from 19, a nonce from 24 and one half of a key
// from 32
static Bytes make_request() {
  Bytes request(40);
  request[0] = 0x10;
  const auto label = Label::parse(CODE);
  std::ranges::copy(label->sgtin, &request[1]);
  std::ranges::copy(Bytes{0xC1, 0xC2, 0xC3, 0xC4}, &request[15]);
  std::ranges::copy(Bytes{1, 22, 8, 0x40, 3}, &request[19]);
  std::ranges::copy(Bytes{0xA1, 0xA2, 0xA3, 0xA4}, &request[24]);
  std::ranges::copy(Bytes{1, 2, 3, 4, 5, 6, 7, 8}, &request[32]);
  return request;
}

// As recorded, from two devices with mains power and one with a battery
TEST(HomematicIPPairing, KnowsWhichDeviceIsAlwaysListening) {
  for (const auto &[mode, expected] : {std::pair{0x00, true}, {0x40, true}, {0x04, false}}) {
    Bytes payload = make_request();
    payload[22] = mode;
    const Frame frame = Frame::plain(DEVICE, ACCESS_POINT, Content::CONTENT_NETWORK_MANAGEMENT, payload);
    EXPECT_EQ(PairingRequest::parse(frame)->is_always_listening(), expected) << mode;
  }
}

TEST(HomematicIPPairing, ReadsARequest) {
  Bytes payload = make_request();
  const Frame frame = Frame::plain(DEVICE, ACCESS_POINT, Content::CONTENT_NETWORK_MANAGEMENT, payload);
  const auto request = PairingRequest::parse(frame);
  ASSERT_TRUE(request.has_value());
  EXPECT_TRUE(std::ranges::equal(request->sgtin, Label::parse(CODE)->sgtin));
  EXPECT_EQ(request->type, 0xC1C2C3C4u);
  EXPECT_TRUE(std::ranges::equal(request->version, Bytes{1, 22, 8}));
  EXPECT_TRUE(std::ranges::equal(request->mode, Bytes{0x40, 3}));
  EXPECT_TRUE(std::ranges::equal(request->nonce, Bytes{0xA1, 0xA2, 0xA3, 0xA4}));
  EXPECT_TRUE(std::ranges::equal(request->key_part, Bytes{1, 2, 3, 4, 5, 6, 7, 8}));
  const auto is_request = [](const Frame &other) { return PairingRequest::parse(other).has_value(); };
  const auto make_plain = [&payload](Content content) { return Frame::plain(DEVICE, ACCESS_POINT, content, payload); };
  EXPECT_FALSE(is_request(make_plain(Content::CONTENT_APPLICATION)));
  Frame encrypted =
      Frame::encrypted(DEVICE, ACCESS_POINT, Content::CONTENT_NETWORK_MANAGEMENT, payload, 1, NETWORK_KEY);
  ASSERT_TRUE(encrypted.decrypt(NETWORK_KEY));
  EXPECT_FALSE(is_request(encrypted));
  payload.resize(43);  // Some devices send more
  EXPECT_TRUE(is_request(make_plain(Content::CONTENT_NETWORK_MANAGEMENT)));
  payload.resize(39);
  EXPECT_FALSE(is_request(make_plain(Content::CONTENT_NETWORK_MANAGEMENT)));
  payload.resize(40);
  payload[0] = 0x30;
  EXPECT_FALSE(is_request(make_plain(Content::CONTENT_NETWORK_MANAGEMENT)));
}

// Encrypted with Python cryptography. A recorded one would give away the network key.
TEST(HomematicIPPairing, GivesTheNetworkKeyToADevice) {
  const Bytes payload = make_request();
  const Frame frame = Frame::plain(DEVICE, ACCESS_POINT, Content::CONTENT_NETWORK_MANAGEMENT, payload);
  const std::array<uint8_t, 12> random{0xB1, 0xB2, 0xB3, 0xB4, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18};
  EXPECT_EQ(
      make_pairing_accept(*Label::parse(CODE), *PairingRequest::parse(frame), NETWORK_KEY, DEVICE, 1800000000, random),
      (PairingAccept{0x20, 0x02, 0xB1, 0xB2, 0xB3, 0xB4, 0xBF, 0xC0, 0x6A, 0xF5, 0x11, 0x12, 0x13, 0x14, 0x15,
                     0x16, 0x17, 0x18, 0xFC, 0x01, 0xA9, 0x19, 0xDA, 0x92, 0x8F, 0x6B, 0xEB, 0x53, 0x81, 0xA5,
                     0x25, 0x21, 0x49, 0xC9, 0x12, 0x34, 0x57, 0x6B, 0x49, 0xD2, 0x00, 0xB0, 0xED, 0xF5, 0x2C}));
}

TEST(HomematicIPPairing, RecognizesTheConfirmation) {
  const auto confirms = [](Content content, uint8_t type) {
    Frame frame = Frame::encrypted(DEVICE, ACCESS_POINT, content, Bytes{type}, 1, NETWORK_KEY);
    return frame.decrypt(NETWORK_KEY) && confirms_pairing(frame);
  };
  EXPECT_TRUE(confirms(Content::CONTENT_NETWORK_MANAGEMENT, 0x30));
  EXPECT_FALSE(confirms(Content::CONTENT_NETWORK_MANAGEMENT, 0x20));
  EXPECT_FALSE(confirms(Content::CONTENT_APPLICATION, 0x30));
}

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
