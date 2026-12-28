#include "sx127x_test_helpers.h"
#include <cmath>

namespace esphome::sx127x::testing {

// The test radio is at 433.92 MHz, on the low frequency port
TEST(SX127xRssi, LoRaReadsTheChannelWhileListening) {
  RadioHardware hw;
  hw.configure(true, true);
  hw.regs[REG_RSSI_VALUE] = 50;
  EXPECT_FLOAT_EQ(hw.radio.get_rssi_instant(), 50.0f - 164.0f);
}

TEST(SX127xRssi, FskReadsTheChannelWhileListening) {
  RadioHardware hw;
  hw.configure(false, true);
  hw.regs[REG_RSSI_VALUE_FSK] = 221;
  EXPECT_FLOAT_EQ(hw.radio.get_rssi_instant(), -110.5f);
}

// During a packet the reading is the packet's power, not the noise floor
TEST(SX127xRssi, NotDuringAPacket) {
  RadioHardware hw;
  hw.configure(true, true);
  hw.regs[REG_MODEM_STAT] = MODEM_STAT_HEADER_VALID;
  EXPECT_TRUE(std::isnan(hw.radio.get_rssi_instant()));
}

TEST(SX127xRssi, ReadsAfterReceiveIsStartedByAnAction) {
  RadioHardware hw;
  hw.configure(false, false);
  hw.radio.set_mode_rx();
  hw.regs[REG_RSSI_VALUE_FSK] = 221;
  EXPECT_FLOAT_EQ(hw.radio.get_rssi_instant(), -110.5f);
}

TEST(SX127xRssi, NotAfterTheRadioIsPutToSleep) {
  RadioHardware hw;
  hw.configure(true, true);
  hw.radio.set_mode_sleep();
  EXPECT_TRUE(std::isnan(hw.radio.get_rssi_instant()));
}

static float rssi_at(RadioHardware &hw, uint32_t now) {
  LoopBlockingGuard clock{nullptr, nullptr, now};
  return hw.radio.get_rssi_instant();
}

// 8 preamble bytes, 1 sync byte and 1 to spare at 4800 bps: 17 ms
TEST(SX127xRssi, FskADetectedPreambleHoldsForThePreambleAndSyncWord) {
  RadioHardware hw;
  hw.configure(false, true);
  hw.regs[REG_RSSI_VALUE_FSK] = 221;
  hw.regs[REG_IRQ_FLAGS_1] = IRQ_FLAGS_1_PREAMBLE_DETECT;
  EXPECT_TRUE(std::isnan(rssi_at(hw, 1000)));
  EXPECT_TRUE(std::isnan(rssi_at(hw, 1016)));
  EXPECT_EQ(hw.regs[REG_IRQ_FLAGS_1], IRQ_FLAGS_1_PREAMBLE_DETECT);
  EXPECT_TRUE(std::isnan(rssi_at(hw, 1017)));
  EXPECT_EQ(hw.regs[REG_IRQ_FLAGS_1], 0);
  EXPECT_FLOAT_EQ(rssi_at(hw, 1018), -110.5f);
}

TEST(SX127xRssi, FskAPreambleFollowedByASyncWordIsNotCleared) {
  RadioHardware hw;
  hw.configure(false, true);
  hw.regs[REG_IRQ_FLAGS_1] = IRQ_FLAGS_1_PREAMBLE_DETECT;
  EXPECT_TRUE(std::isnan(rssi_at(hw, 1000)));
  hw.regs[REG_IRQ_FLAGS_1] |= IRQ_FLAGS_1_SYNC_ADDRESS_MATCH;
  EXPECT_TRUE(std::isnan(rssi_at(hw, 1100)));
  EXPECT_NE(hw.regs[REG_IRQ_FLAGS_1] & IRQ_FLAGS_1_PREAMBLE_DETECT, 0);
}

TEST(SX127xRssi, FskReadsInFsRx) {
  RadioHardware hw;
  hw.configure(false, true);
  hw.regs[REG_OP_MODE] = (hw.regs[REG_OP_MODE] & ~MODE_MASK) | MODE_RX_FS;
  hw.regs[REG_RSSI_VALUE_FSK] = 221;
  EXPECT_FLOAT_EQ(hw.radio.get_rssi_instant(), -110.5f);
}

TEST(SX127xRssi, FskNotDuringAPacket) {
  RadioHardware hw;
  hw.configure(false, true);
  hw.regs[REG_IRQ_FLAGS_1] = IRQ_FLAGS_1_PREAMBLE_DETECT | IRQ_FLAGS_1_SYNC_ADDRESS_MATCH;
  EXPECT_TRUE(std::isnan(hw.radio.get_rssi_instant()));
  hw.regs[REG_IRQ_FLAGS_1] = 0;
  hw.receive({0x01});
  EXPECT_TRUE(std::isnan(hw.radio.get_rssi_instant()));
}

TEST(SX127xRssi, LoRaNotDuringAPreamble) {
  RadioHardware hw;
  hw.configure(true, true);
  hw.regs[REG_MODEM_STAT] = MODEM_STAT_SIGNAL_DETECTED;
  EXPECT_TRUE(std::isnan(hw.radio.get_rssi_instant()));
}

TEST(SX127xRssi, NotWhileAsleepOrSending) {
  RadioHardware asleep;
  asleep.configure(true, false);
  EXPECT_TRUE(std::isnan(asleep.radio.get_rssi_instant()));
  RadioHardware hw;
  hw.configure(true, true);
  TransmitListener listener;
  hw.auto_complete = false;
  ASSERT_EQ(hw.radio.start_transmit_async(&listener, hw.packet), SX127xError::SX127X_ERROR_NONE);
  EXPECT_TRUE(std::isnan(hw.radio.get_rssi_instant()));
  EXPECT_TRUE(hw.radio.cancel_transmit_async(&listener));
}

}  // namespace esphome::sx127x::testing
