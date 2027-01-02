#ifdef USE_HOST
#include "cmt2300a_test_helpers.h"
#include "esphome/components/logger/logger.h"

namespace esphome::cmt2300a::testing {

/// A radio that has not been set up yet.
class CMT2300ASetup : public ::testing::Test {
 protected:
  // Its timers run on during later tests, so it must work again
  void TearDown() override {
    this->hw.stuck_mode = 0;
    App.scheduler.call(millis());
  }
  /// The driver checks the radio every second.
  void wait_for_check() {
    delay(1100);
    App.scheduler.call(millis());
  }
  /// The radio reports the fault, and once it is gone, works again after the next check.
  void expect_recovers() {
    EXPECT_TRUE(this->hw.radio.status_has_warning());
    this->hw.stuck_mode = 0;
    this->hw.never_sent = false;
    this->wait_for_check();
    EXPECT_FALSE(this->hw.radio.status_has_warning());
    EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300A_ERROR_NONE);
  }

  RadioHardware &hw{new_radio()};
  Recorder &recorder{hw.recorder};
};

/// A radio that receives.
class CMT2300ATest : public CMT2300ASetup {
 protected:
  void SetUp() override { this->hw.radio.call(); }
};

TEST_F(CMT2300ATest, SetupWritesTheRegistersAndReceives) {
  EXPECT_FALSE(this->hw.radio.is_failed());
  EXPECT_TRUE(this->hw.has_the_registers());
  EXPECT_EQ(this->hw.mode, MODE_RX);
}

struct SetupFault {
  const char *name;
  void (*apply)(Chip &chip);
};
class CMT2300ASetupFault : public CMT2300ASetup, public ::testing::WithParamInterface<SetupFault> {};

TEST_P(CMT2300ASetupFault, FailsWithoutAttachingTheInterrupt) {
  GetParam().apply(this->hw);
  const uint32_t start = millis();
  this->hw.radio.call();
  EXPECT_LT(millis() - start, 100);
  EXPECT_TRUE(this->hw.radio.is_failed());
  EXPECT_NE(this->hw.interrupt.get_interrupt_type(), gpio::INTERRUPT_RISING_EDGE);
  EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300A_ERROR_NOT_READY);
}

INSTANTIATE_TEST_SUITE_P(Faults, CMT2300ASetupFault,
                         ::testing::Values(
                             // As read from a line that nothing drives
                             SetupFault{"NoRadio", [](Chip &chip) { chip.stuck_mode = 0x0F; }},
                             SetupFault{"RegisterNotWritten", [](Chip &chip) { chip.broken_register = 0x5F; }},
                             SetupFault{"NoInterruptPin", [](Chip &chip) { chip.interrupt_connected = false; }}),
                         [](const ::testing::TestParamInfo<SetupFault> &info) { return std::string(info.param.name); });

// The input of a pin can be off until it is set up
TEST_F(CMT2300ASetup, SetsTheInterruptPinUpBeforeCheckingIt) {
  this->hw.interrupt_connected = false;  // The check fails, and nothing after it runs
  const uint32_t baud_rate = logger::global_logger->get_baud_rate();
  logger::global_logger->set_baud_rate(115200);  // The test logger only prints with a baud rate
  ::testing::internal::CaptureStdout();
  this->hw.radio.call();
  const std::string log = ::testing::internal::GetCapturedStdout();
  logger::global_logger->set_baud_rate(baud_rate);
  EXPECT_NE(log.find("Setting pin 27 mode"), std::string::npos);
  EXPECT_NE(log.find("irq_pin must be connected to GPIO2 or GPIO3"), std::string::npos);
}

TEST_F(CMT2300ATest, AttachesTheInterrupt) {
  EXPECT_EQ(this->hw.interrupt.get_interrupt_type(), gpio::INTERRUPT_RISING_EDGE);
}

class CMT2300AInterruptPin : public CMT2300ASetup, public ::testing::WithParamInterface<uint8_t> {};

TEST_P(CMT2300AInterruptPin, WorksOnEitherOutput) {
  this->hw.interrupt_gpio = GetParam();
  this->hw.radio.call();
  EXPECT_FALSE(this->hw.radio.is_failed());
  EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300A_ERROR_NONE);
  this->hw.reset();
  this->wait_for_check();
  this->hw.receive({1, 7});
  EXPECT_EQ(this->recorder.packets, Packets({{7}}));
}

INSTANTIATE_TEST_SUITE_P(Outputs, CMT2300AInterruptPin, ::testing::Values(2, 3));

// Values from the datasheet: 0x00 RX_ACTIVE, 0x0A TX_DONE, 0x19 PKT_DONE; 0x20 is the polarity, only in INT1's register
TEST_F(CMT2300ATest, BothInterruptsCarryTheSameEvents) {
  EXPECT_EQ(this->hw.regs[0x65], 0x20);
  EXPECT_EQ(this->hw.int1_controls, Bytes({0x00, 0x20, 0x00, 0x19}));
  EXPECT_EQ(this->hw.int2_controls, Bytes({0x00, 0x00, 0x00, 0x19}));
  this->hw.int1_controls.clear();
  this->hw.int2_controls.clear();
  EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300A_ERROR_NONE);
  EXPECT_EQ(this->hw.int1_controls, Bytes({0x0A, 0x19}));
  EXPECT_EQ(this->hw.int2_controls, Bytes({0x0A, 0x19}));
}

// An on_boot automation can run before setup()
TEST_F(CMT2300ASetup, KeepsAModeRequestedBeforeIt) {
  EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300A_ERROR_NOT_READY);
  this->hw.radio.set_mode_sleep();
  this->hw.radio.call();
  EXPECT_EQ(this->hw.mode, MODE_SLEEP);
}

TEST_F(CMT2300ASetup, SendsOnlyWithAnOutputPower) {
  this->hw.radio.set_pa_power(NO_PA_POWER);
  this->hw.radio.call();
  EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300A_ERROR_INVALID_PARAMS);
  EXPECT_TRUE(this->hw.sent.empty());
  EXPECT_EQ(this->hw.mode, MODE_RX);
}

TEST_F(CMT2300ASetup, ReceivesAgainAfterAResetWithoutRxStart) {
  this->hw.radio.set_rx_start(false);
  this->hw.radio.call();
  this->hw.radio.set_mode_rx();
  this->hw.reset();
  this->wait_for_check();
  EXPECT_EQ(this->hw.mode, MODE_RX);
}

TEST_F(CMT2300ASetup, SleepsWithoutRxStart) {
  this->hw.radio.set_rx_start(false);
  this->hw.radio.call();
  EXPECT_EQ(this->hw.mode, MODE_SLEEP);
  EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300A_ERROR_NONE);
  EXPECT_EQ(this->hw.mode, MODE_SLEEP);
}

TEST_F(CMT2300ATest, ReceivesAPacket) {
  this->hw.start_packet(68);
  this->hw.radio.loop();
  EXPECT_TRUE(this->recorder.packets.empty());
  this->hw.end_packet({3, 0x81, 0x00, 0xFF});
  this->hw.radio.loop();
  EXPECT_EQ(this->recorder.packets, Packets({{0x81, 0x00, 0xFF}}));
  EXPECT_FALSE(this->hw.read_outside_standby);
  EXPECT_EQ(this->recorder.rssi, -60);
  EXPECT_EQ(this->hw.mode, MODE_RX);
}

TEST_F(CMT2300ATest, CallbackRunsWhileTheNextPacketArrives) {
  this->recorder.action = [this]() {
    EXPECT_EQ(this->hw.mode, MODE_RX);
    this->hw.start_packet(68);
    this->recorder.action = nullptr;
  };
  this->hw.receive({1, 1});
  this->hw.end_packet({1, 2});
  this->hw.radio.loop();
  EXPECT_EQ(this->recorder.packets, Packets({{1}, {2}}));
}

TEST_F(CMT2300ATest, CallbackCanReply) {
  this->recorder.action = [this]() { EXPECT_EQ(this->hw.radio.transmit_packet({9, 8}), CMT2300A_ERROR_NONE); };
  this->hw.receive({1, 1});
  EXPECT_EQ(this->hw.sent, Packets({{9, 8}}));
  EXPECT_EQ(this->hw.mode, MODE_RX);
}

struct BadPacket {
  Bytes fifo;
  bool crc_ok;
};
class CMT2300ABadPacket : public CMT2300ATest, public ::testing::WithParamInterface<BadPacket> {};

TEST_P(CMT2300ABadPacket, IsDroppedAndTheNextOneArrives) {
  this->hw.receive(GetParam().fifo, GetParam().crc_ok);
  EXPECT_TRUE(this->recorder.packets.empty());
  this->hw.receive({1, 7});
  EXPECT_EQ(this->recorder.packets, Packets({{7}}));
}

INSTANTIATE_TEST_SUITE_P(Packets, CMT2300ABadPacket,
                         ::testing::Values(BadPacket{{}, false}, BadPacket{{0}, true}, BadPacket{{64, 1, 2}, true}));

TEST_F(CMT2300ATest, WrongCrcTakesTheWaitingPacketWithIt) {
  this->hw.packet_arrives({1, 7});
  this->hw.receive({}, false);
  EXPECT_TRUE(this->recorder.packets.empty());
  EXPECT_EQ(this->hw.mode, MODE_RX);
}

struct CrcFlag {
  bool crc_enable;
  Packets expected;
};
class CMT2300ACrcFlag : public CMT2300ASetup, public ::testing::WithParamInterface<CrcFlag> {
 protected:
  void SetUp() override {
    this->hw.radio.set_crc_enable(GetParam().crc_enable);
    this->hw.radio.call();
  }
};

// With a CRC, a packet without the flag is one whose CRC was wrong, as if the FIFO was not emptied
TEST_P(CMT2300ACrcFlag, IsOnlyNeededWithACrc) {
  this->hw.packet_arrives({1, 7});
  this->hw.regs[REG_INT_FLAGS] &= ~INT_CRC_OK;
  this->hw.radio.loop();
  EXPECT_EQ(this->recorder.packets, GetParam().expected);
}

INSTANTIATE_TEST_SUITE_P(Crc, CMT2300ACrcFlag, ::testing::Values(CrcFlag{true, {}}, CrcFlag{false, {{7}}}));

// The wrong CRC empties the FIFO but leaves CRC_OK set, and the next packet is still arriving
TEST_F(CMT2300ASetup, PartOfAPacketAfterAWrongCrcIsDropped) {
  this->hw.radio.set_crc_enable(true);
  this->hw.radio.call();
  this->hw.packet_arrives({1, 7});
  this->hw.packet_arrives({}, false);
  this->hw.fifo = {3, 9, 8};
  this->hw.radio.loop();
  EXPECT_TRUE(this->recorder.packets.empty());
  EXPECT_EQ(this->hw.mode, MODE_RX);
}

TEST_F(CMT2300ATest, OnlyTheFirstOfTwoWaitingPacketsIsRead) {
  this->hw.packet_arrives({1, 7});
  this->hw.receive({1, 8});
  this->hw.radio.loop();
  EXPECT_EQ(this->recorder.packets, Packets({{7}}));
}

TEST_F(CMT2300ATest, SendingEndsTheRequestedMode) {
  this->hw.radio.set_mode_standby();
  EXPECT_EQ(this->hw.mode, MODE_STANDBY);
  EXPECT_EQ(this->hw.radio.transmit_packet({9}), CMT2300A_ERROR_NONE);
  EXPECT_EQ(this->hw.mode, MODE_RX);
  // Also after a reset
  this->hw.reset();
  this->wait_for_check();
  EXPECT_EQ(this->hw.mode, MODE_RX);
}

TEST_F(CMT2300ATest, SendsOnlyItsOwnBytes) {
  this->hw.fifo = {1, 2, 3};
  EXPECT_EQ(this->hw.radio.transmit_packet({9}), CMT2300A_ERROR_NONE);
  EXPECT_EQ(this->hw.sent, Packets({{9}}));
}

TEST_F(CMT2300ATest, AcceptsASendThatEndsAtOnce) {
  this->hw.sends_at_once = true;
  EXPECT_EQ(this->hw.radio.transmit_packet({9}), CMT2300A_ERROR_NONE);
  EXPECT_EQ(this->hw.mode, MODE_RX);
}

TEST_F(CMT2300ATest, WaitingPacketSurvivesStartingToReceive) {
  this->hw.packet_arrives({1, 7});
  this->hw.radio.set_mode_rx();
  this->hw.radio.loop();
  EXPECT_EQ(this->recorder.packets, Packets({{7}}));
}

Bytes largest_packet() {
  Bytes packet(CMT2300A_MAX_PACKET_SIZE);
  for (size_t i = 0; i < packet.size(); i++)
    packet[i] = i * 7;
  return packet;
}

TEST_F(CMT2300ATest, SendsTheLargestPacket) {
  const Bytes packet = largest_packet();
  EXPECT_EQ(this->hw.radio.transmit_packet(packet), CMT2300A_ERROR_NONE);
  EXPECT_EQ(this->hw.sent, Packets({packet}));
  EXPECT_EQ(this->hw.sent_length, packet.size());
}

TEST_F(CMT2300ATest, ReceivesTheLargestPacket) {
  const Bytes packet = largest_packet();
  Bytes fifo = packet;
  fifo.insert(fifo.begin(), packet.size());
  this->hw.receive(fifo);
  EXPECT_EQ(this->recorder.packets, Packets({packet}));
}

class CMT2300AFixedLength : public CMT2300ATest {
 protected:
  void SetUp() override {
    this->hw.radio.set_payload_length(3);
    CMT2300ATest::SetUp();
  }
};

TEST_F(CMT2300AFixedLength, SendsWithoutALengthByte) {
  EXPECT_EQ(this->hw.radio.transmit_packet({1, 2, 3}), CMT2300A_ERROR_NONE);
  EXPECT_EQ(this->hw.sent, Packets({{1, 2, 3}}));
  EXPECT_EQ(this->hw.sent_length, REGISTERS[REG_PAYLOAD_LENGTH]);
}

TEST_F(CMT2300AFixedLength, ReceivesWithoutALengthByte) {
  this->hw.receive({4, 5, 6});
  EXPECT_EQ(this->recorder.packets, Packets({{4, 5, 6}}));
}

TEST_F(CMT2300AFixedLength, RefusesToSendAnotherLength) {
  EXPECT_EQ(this->hw.radio.transmit_packet({1, 2}), CMT2300A_ERROR_INVALID_PARAMS);
}

TEST_F(CMT2300ATest, RefusesToSendAnEmptyOrTooLongPacket) {
  EXPECT_EQ(this->hw.radio.transmit_packet({}), CMT2300A_ERROR_INVALID_PARAMS);
  EXPECT_EQ(this->hw.radio.transmit_packet(Bytes(CMT2300A_MAX_PACKET_SIZE + 1)), CMT2300A_ERROR_INVALID_PARAMS);
  EXPECT_TRUE(this->hw.sent.empty());
}

TEST_F(CMT2300ATest, WaitingPacketSurvivesASend) {
  this->hw.packet_arrives({1, 7});
  EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300A_ERROR_BUSY);
  this->hw.radio.loop();
  EXPECT_EQ(this->recorder.packets.size(), 1);
  EXPECT_TRUE(this->hw.sent.empty());
}

TEST_F(CMT2300ATest, PacketThatArrivesAsASendStartsIsKept) {
  this->hw.arrives_last = {1, 7};
  EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300A_ERROR_BUSY);
  this->wait_for_check();
  this->hw.radio.loop();
  EXPECT_EQ(this->recorder.packets, Packets{{7}});
  EXPECT_TRUE(this->hw.sent.empty());
  EXPECT_EQ(this->hw.mode, MODE_RX);
  EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300A_ERROR_NONE);
}

TEST_F(CMT2300ATest, SendThatNeverEndsIsStopped) {
  this->hw.never_sent = true;
  const uint32_t start = millis();
  EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300A_ERROR_TIMEOUT);
  EXPECT_GE(millis() - start, 4000);
  EXPECT_LT(millis() - start, 4100);
  EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300A_ERROR_NOT_READY);
  EXPECT_NE(this->hw.mode, MODE_TX);
  this->expect_recovers();
}

TEST_F(CMT2300ATest, SendAfterAResetFailsWithoutWaiting) {
  this->hw.reset();
  this->hw.never_sent = true;
  const uint32_t start = millis();
  EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300A_ERROR_NOT_READY);
  EXPECT_LT(millis() - start, 100);
  EXPECT_TRUE(this->hw.sent.empty());
  this->expect_recovers();
}

TEST_F(CMT2300ATest, ModeRequestedDuringTheRecoveryIsKept) {
  this->hw.reset();
  EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300A_ERROR_NOT_READY);
  this->hw.radio.set_mode_sleep();
  this->wait_for_check();
  EXPECT_FALSE(this->hw.radio.status_has_warning());
  EXPECT_EQ(this->hw.mode, MODE_SLEEP);
}

TEST_F(CMT2300ATest, ResetWhileAsleepIsNoticed) {
  this->hw.radio.set_mode_sleep();
  this->hw.reset();
  this->wait_for_check();
  EXPECT_EQ(this->hw.mode, MODE_SLEEP);
  EXPECT_TRUE(this->hw.has_the_registers());
}

TEST_F(CMT2300ATest, ConfiguresARadioThatStoppedReceiving) {
  this->hw.mode = MODE_STANDBY;
  this->hw.regs[0x63] = 1;  // The driver does not write it, so only a reset clears it
  this->wait_for_check();
  EXPECT_EQ(this->hw.regs[0x63], 0);
  EXPECT_EQ(this->hw.mode, MODE_RX);
  EXPECT_TRUE(this->hw.has_the_registers());
}

TEST_F(CMT2300ATest, ChecksForAMissedInterrupt) {
  this->hw.radio.loop();
  this->wait_for_check();
  EXPECT_TRUE(this->hw.radio.is_idle());
  this->hw.packet_arrives({1, 7});  // The pin of the host platform calls no interrupt
  this->wait_for_check();
  EXPECT_FALSE(this->hw.radio.is_idle());
}

static constexpr uint8_t UNKNOWN_MODE = 0x08;

/// A radio whose commands all lead to the same mode from some point on.
class CMT2300AStuck : public CMT2300ATest {
 protected:
  void expect_reported_and_recovers(uint8_t mode, const std::function<void()> &use) {
    this->hw.stuck_mode = mode;
    const uint32_t start = millis();
    use();
    EXPECT_LT(millis() - start, 100);
    EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300A_ERROR_NOT_READY);
    EXPECT_TRUE(this->hw.sent.empty());
    this->expect_recovers();
  }
};

struct StuckUse {
  const char *name;
  uint8_t mode;
  void (*use)(CMT2300A &radio);
};
class CMT2300AStuckUse : public CMT2300AStuck, public ::testing::WithParamInterface<StuckUse> {};

TEST_P(CMT2300AStuckUse, IsReportedAndRecovers) {
  this->expect_reported_and_recovers(GetParam().mode, [this]() { GetParam().use(this->hw.radio); });
}

static void send_fails(CMT2300A &radio) { EXPECT_EQ(radio.transmit_packet({1}), CMT2300A_ERROR_NOT_READY); }

INSTANTIATE_TEST_SUITE_P(Uses, CMT2300AStuckUse,
                         ::testing::Values(StuckUse{"InAModeAction", UNKNOWN_MODE,
                                                    [](CMT2300A &radio) { radio.set_mode_sleep(); }},
                                           StuckUse{"BeforeASend", UNKNOWN_MODE, send_fails},
                                           StuckUse{"WhenASendStarts", MODE_STANDBY, send_fails}),
                         [](const ::testing::TestParamInfo<StuckUse> &info) { return std::string(info.param.name); });

TEST_F(CMT2300AStuck, BeforeAPacketIsRead) {
  this->hw.packet_arrives({1, 7});
  this->expect_reported_and_recovers(UNKNOWN_MODE, [this]() { this->hw.radio.loop(); });
  EXPECT_TRUE(this->recorder.packets.empty());
}

TEST_F(CMT2300AStuck, AfterAPacketWasRead) {
  this->hw.packet_arrives({1, 7});
  this->expect_reported_and_recovers(MODE_STANDBY, [this]() { this->hw.radio.loop(); });
  EXPECT_EQ(this->recorder.packets, Packets({{7}}));
}

TEST_F(CMT2300ATest, RetriesUntilTheRadioResponds) {
  this->hw.mode = this->hw.stuck_mode = UNKNOWN_MODE;
  this->wait_for_check();
  EXPECT_EQ(this->hw.radio.transmit_packet({1}), CMT2300A_ERROR_NOT_READY);
  this->expect_recovers();
  EXPECT_EQ(this->hw.mode, MODE_RX);
}

TEST_F(CMT2300ATest, StaysAsleep) {
  this->hw.radio.set_mode_sleep();
  this->wait_for_check();
  EXPECT_EQ(this->hw.mode, MODE_SLEEP);
  this->hw.radio.set_mode_rx();
  EXPECT_EQ(this->hw.mode, MODE_RX);
}

}  // namespace esphome::cmt2300a::testing
#endif  // USE_HOST
