#ifdef USE_HOST
#include "cmt2300a_test_helpers.h"

namespace esphome::cmt2300a::testing {

class CMT2300ATest : public ::testing::Test {
 protected:
  void SetUp() override { this->hw.radio.call(); }
  void TearDown() override {
    this->hw.stuck_mode = 0;
    App.scheduler.call(millis());
  }
  /// Lets the timers run.
  void pass(uint32_t ms) {
    delay(ms);
    App.scheduler.call(millis());
  }

  RadioHardware &hw{new_radio()};
  Recorder &recorder{hw.recorder};
};

TEST_F(CMT2300ATest, SetupWritesTheRegistersAndReceives) {
  EXPECT_FALSE(this->hw.radio.is_failed());
  EXPECT_TRUE(std::equal(REGISTERS.begin(), REGISTERS.end(), this->hw.regs.begin()));
  EXPECT_EQ(this->hw.mode, MODE_RX);
  EXPECT_FALSE(this->hw.radio.is_receiving());
}

TEST(CMT2300ASetup, FailsWithoutARadio) {
  RadioHardware &hw = new_radio();
  hw.stuck_mode = 0x0F;  // As read from a line that nothing drives
  hw.radio.call();
  EXPECT_TRUE(hw.radio.is_failed());
  EXPECT_EQ(hw.radio.transmit_packet({1}), CMT2300AError::CMT2300A_ERROR_NOT_READY);
}

TEST(CMT2300ASetup, SleepsWithoutRxStart) {
  RadioHardware &hw = new_radio();
  hw.radio.set_rx_start(false);
  hw.radio.call();
  EXPECT_EQ(hw.mode, MODE_SLEEP);
  EXPECT_EQ(hw.radio.transmit_packet({1}), CMT2300AError::CMT2300A_ERROR_NONE);
  EXPECT_EQ(hw.mode, MODE_SLEEP);
}

TEST_F(CMT2300ATest, ReceivesFromTheSyncWordUntilThePacketIsRead) {
  this->hw.start_packet(68);
  EXPECT_TRUE(this->hw.radio.is_receiving());
  this->hw.radio.loop();
  EXPECT_TRUE(this->recorder.packets.empty());
  this->hw.end_packet({3, 0x81, 0x00, 0xFF});
  EXPECT_TRUE(this->hw.radio.is_receiving());
  this->hw.radio.loop();
  EXPECT_EQ(this->recorder.packets, std::vector<Bytes>({{0x81, 0x00, 0xFF}}));
  EXPECT_EQ(this->recorder.rssi, -60);
  EXPECT_FALSE(this->hw.radio.is_receiving());
  EXPECT_EQ(this->hw.mode, MODE_RX);
}

TEST_F(CMT2300ATest, ListenerRunsWhileTheNextPacketArrives) {
  this->recorder.action = [this]() {
    EXPECT_EQ(this->hw.mode, MODE_RX);
    this->hw.start_packet(68);
    this->recorder.action = nullptr;
  };
  this->hw.start_packet(68);
  this->hw.end_packet({1, 1});
  this->hw.radio.loop();
  this->hw.end_packet({1, 2});
  this->hw.radio.loop();
  EXPECT_EQ(this->recorder.packets, std::vector<Bytes>({{1}, {2}}));
}

TEST_F(CMT2300ATest, ListenerCanReply) {
  this->recorder.action = [this]() {
    EXPECT_EQ(this->hw.radio.transmit_packet({9, 8}), CMT2300AError::CMT2300A_ERROR_NONE);
  };
  this->hw.start_packet(68);
  this->hw.end_packet({1, 1});
  this->hw.radio.loop();
  EXPECT_EQ(this->hw.sent, std::vector<Bytes>({{9, 8}}));
  EXPECT_EQ(this->hw.mode, MODE_RX);
}

struct BadPacket {
  Bytes fifo;
  bool crc_ok;
};
class CMT2300ABadPacket : public CMT2300ATest, public ::testing::WithParamInterface<BadPacket> {};

TEST_P(CMT2300ABadPacket, IsDroppedAndTheNextOneArrives) {
  this->hw.start_packet(68);
  this->hw.end_packet(GetParam().fifo, GetParam().crc_ok);
  this->hw.radio.loop();
  EXPECT_TRUE(this->recorder.packets.empty());
  this->hw.start_packet(68);
  this->hw.end_packet({1, 7});
  this->hw.radio.loop();
  EXPECT_EQ(this->recorder.packets, std::vector<Bytes>({{7}}));
}

INSTANTIATE_TEST_SUITE_P(Packets, CMT2300ABadPacket,
                         ::testing::Values(BadPacket{{}, false}, BadPacket{{0}, true}, BadPacket{{64, 1, 2}, true}));

TEST_F(CMT2300ATest, LargestPacket) {
  Bytes packet(CMT2300A_MAX_PACKET_SIZE);
  for (size_t i = 0; i < packet.size(); i++)
    packet[i] = i * 7;
  EXPECT_EQ(this->hw.radio.transmit_packet(packet), CMT2300AError::CMT2300A_ERROR_NONE);
  EXPECT_EQ(this->hw.sent, std::vector<Bytes>({packet}));
  EXPECT_EQ(this->hw.sent_length, packet.size());

  Bytes fifo = packet;
  fifo.insert(fifo.begin(), packet.size());
  this->hw.start_packet(68);
  this->hw.end_packet(fifo);
  this->hw.radio.loop();
  EXPECT_EQ(this->recorder.packets, std::vector<Bytes>({packet}));
}

TEST(CMT2300AFixedLength, HasNoLengthByte) {
  RadioHardware &hw = new_radio();
  hw.radio.set_payload_length(3);
  hw.radio.call();
  EXPECT_EQ(hw.radio.transmit_packet({1, 2}), CMT2300AError::CMT2300A_ERROR_INVALID_PARAMS);
  EXPECT_EQ(hw.radio.transmit_packet({1, 2, 3}), CMT2300AError::CMT2300A_ERROR_NONE);
  EXPECT_EQ(hw.sent_length, REGISTERS[REG_PAYLOAD_LENGTH]);
  hw.start_packet(68);
  hw.end_packet({4, 5, 6});
  hw.radio.loop();
  EXPECT_EQ(hw.recorder.packets, std::vector<Bytes>({{4, 5, 6}}));
}

TEST_F(CMT2300ATest, RefusesToSend) {
  EXPECT_EQ(this->hw.radio.transmit_packet({}), CMT2300AError::CMT2300A_ERROR_INVALID_PARAMS);
  EXPECT_EQ(this->hw.radio.transmit_packet(Bytes(64)), CMT2300AError::CMT2300A_ERROR_INVALID_PARAMS);
  this->hw.start_packet(68);
  this->hw.end_packet({1, 7});
  EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300AError::CMT2300A_ERROR_BUSY);
  this->hw.radio.loop();
  EXPECT_EQ(this->recorder.packets.size(), 1);
  EXPECT_TRUE(this->hw.sent.empty());
}

TEST_F(CMT2300ATest, SendThatNeverEndsIsStopped) {
  this->hw.never_sent = true;
  EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300AError::CMT2300A_ERROR_TIMEOUT);
  EXPECT_EQ(this->hw.mode, MODE_RX);
}

TEST_F(CMT2300ATest, ConfiguresARadioThatStoppedReceiving) {
  this->hw.regs = {};  // As after a drop of its supply
  this->hw.mode = MODE_SLEEP;
  this->pass(1100);
  EXPECT_EQ(this->hw.mode, MODE_RX);
  EXPECT_TRUE(std::equal(REGISTERS.begin(), REGISTERS.end(), this->hw.regs.begin()));
}

TEST_F(CMT2300ATest, RetriesUntilTheRadioResponds) {
  this->hw.mode = this->hw.stuck_mode = 0x08;
  this->pass(1100);
  EXPECT_TRUE(this->hw.radio.status_has_warning());
  EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300AError::CMT2300A_ERROR_NOT_READY);
  this->hw.stuck_mode = 0;
  this->pass(1100);
  EXPECT_EQ(this->hw.mode, MODE_RX);
  EXPECT_FALSE(this->hw.radio.status_has_warning());
}

TEST_F(CMT2300ATest, StaysAsleep) {
  this->hw.radio.set_mode_sleep();
  this->pass(1100);
  EXPECT_EQ(this->hw.mode, MODE_SLEEP);
  EXPECT_FALSE(this->hw.radio.is_receiving());
  this->hw.radio.set_mode_rx();
  EXPECT_EQ(this->hw.mode, MODE_RX);
}

}  // namespace esphome::cmt2300a::testing
#endif  // USE_HOST
