#ifdef USE_HOST
#include "../cc1101_test_helpers.h"

#include "esphome/components/cc1101/packet_interface/cc1101_packet_interface.h"

namespace esphome::cc1101::testing {

using packet_interface::PacketBuffer;
using packet_interface::PacketMetaData;

class CC1101LinkTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->link_.add_packet_interface_listener([this](const PacketBuffer &data, const PacketMetaData &meta_data) {
      const auto packet = data.as_span();
      this->received_.emplace_back(packet.begin(), packet.end());
      this->rssi_ = meta_data.rssi;
    });
    this->hw_.radio.call();
    this->link_.call();
  }
  bool send_(const Bytes &packet) { return this->link_.send_to_interface(PacketBuffer(packet), {}); }

  RadioHardware hw_;
  CC1101PacketInterface link_{&this->hw_.radio, CC1101_MAX_PACKET_SIZE};
  std::vector<Bytes> received_;
  float rssi_{0};
};

// As a reliability layer does
TEST_F(CC1101LinkTest, KeepsAPacketThatArrivesRightAfterAReply) {
  this->link_.add_packet_interface_listener(
      [this](const PacketBuffer & /*data*/, const PacketMetaData & /*meta_data*/) {
        if (this->received_.size() == 1) {
          EXPECT_TRUE(this->send_({9}));
          this->hw_.start_packet();
          this->hw_.end_packet({4, 5});
        }
      });
  this->hw_.start_packet();
  this->hw_.end_packet({1, 2, 3});
  this->hw_.radio.loop();
  this->hw_.radio.loop();
  EXPECT_EQ(this->received_, (std::vector<Bytes>{{1, 2, 3}, {4, 5}}));
}

TEST_F(CC1101LinkTest, SendsAndListensAgain) {
  EXPECT_TRUE(this->send_({1, 2, 3}));
  EXPECT_EQ(this->hw_.sent, (std::vector<Bytes>{{3, 1, 2, 3}}));
  EXPECT_EQ(this->hw_.state, State::RX);
}

TEST_F(CC1101LinkTest, SendsUpToTheSizeOfTheFifo) {
  EXPECT_TRUE(this->send_(Bytes(63, 0x55)));
  EXPECT_FALSE(this->send_(Bytes(64, 0x55)));
  ASSERT_EQ(this->hw_.sent.size(), 1u);
  EXPECT_EQ(this->hw_.sent[0].size(), 64u);
}

TEST_F(CC1101LinkTest, KeepsAPacketThatASendFinds) {
  this->hw_.start_packet();
  EXPECT_FALSE(this->send_({1}));
  this->hw_.end_packet({4, 5, 6});
  EXPECT_FALSE(this->send_({1}));  // Not read yet
  this->hw_.radio.loop();
  EXPECT_EQ(this->received_, (std::vector<Bytes>{{4, 5, 6}}));
  EXPECT_FLOAT_EQ(this->rssi_, -58);
  EXPECT_TRUE(this->send_({1}));
  EXPECT_EQ(this->hw_.sent.size(), 1u);
}

}  // namespace esphome::cc1101::testing
#endif  // USE_HOST
