#ifdef USE_HOST
#include "../cmt2300a_test_helpers.h"

#include "esphome/components/cmt2300a/packet_interface/cmt2300a_packet_interface.h"

namespace esphome::cmt2300a::testing {

using packet_interface::PacketBuffer;
using packet_interface::PacketMetaData;

/// A link on a radio that receives.
class CMT2300ALinkTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->link.add_packet_interface_listener([this](const PacketBuffer &data, const PacketMetaData &meta_data) {
      this->received.on_packet(ByteView(data.as_span().data(), data.size()), meta_data.rssi);
    });
    this->hw.radio.call();
    this->link.call();
  }
  bool send(const Bytes &packet) { return this->link.send_to_interface(PacketBuffer(packet), {}); }

  RadioHardware &hw{new_radio()};
  CMT2300APacketInterface link{&hw.radio, CMT2300A_MAX_PACKET_SIZE};
  Recorder received;
};

TEST_F(CMT2300ALinkTest, SendsAndListensAgain) {
  EXPECT_TRUE(this->send({1, 2, 3}));
  EXPECT_EQ(this->hw.sent, Packets({{1, 2, 3}}));
  EXPECT_EQ(this->hw.mode, MODE_RX);
}

TEST_F(CMT2300ALinkTest, SendsUpToTheLargestPacket) {
  EXPECT_TRUE(this->send(Bytes(CMT2300A_MAX_PACKET_SIZE)));
  EXPECT_FALSE(this->send(Bytes(CMT2300A_MAX_PACKET_SIZE + 1)));
  EXPECT_EQ(this->hw.sent.size(), 1);
}

TEST_F(CMT2300ALinkTest, DoesNotSendOverAPacketThatArrives) {
  this->hw.start_packet(68);
  EXPECT_FALSE(this->send({1}));
  EXPECT_TRUE(this->hw.sent.empty());
  this->hw.end_packet({2, 4, 5});
  this->hw.radio.loop();
  EXPECT_EQ(this->received.packets, Packets({{4, 5}}));
  EXPECT_EQ(this->received.rssi, -60);
}

// As a reliability layer replies
TEST_F(CMT2300ALinkTest, KeepsAPacketThatArrivesRightAfterAReply) {
  this->received.action = [this]() {
    EXPECT_TRUE(this->send({9}));
    this->hw.packet_arrives({1, 2});
    this->received.action = nullptr;
  };
  this->hw.receive({1, 1});
  this->hw.radio.loop();
  EXPECT_EQ(this->received.packets, Packets({{1}, {2}}));
}

}  // namespace esphome::cmt2300a::testing
#endif  // USE_HOST
