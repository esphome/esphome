#include "sx126x_test_helpers.h"
#include <algorithm>
#include <cmath>

namespace esphome::sx126x::testing {

using Bytes = std::vector<uint8_t>;

// {0x11, 0x22, 0x33} as a CC1101 sends it: the length byte, the payload and the CRC, whitened with the PN9 sequence
// FF E1 1D 9A ED 85 of TI's design note DN509
static const Bytes PAYLOAD{0x11, 0x22, 0x33};

static Bytes on_air() {
  uint8_t raw[CC1101_RAW_SIZE];
  const size_t size = cc1101_encode(PAYLOAD, raw);
  return {raw, raw + size};
}

// What the radio reads: the packet, and noise up to the fixed length
static Bytes received(const Bytes &packet) {
  Bytes raw(CC1101_RAW_SIZE, 0x5A);
  std::copy(packet.begin(), packet.end(), raw.begin());
  return raw;
}

static void use_cc1101_framing(RadioHardware &hw, bool rx_start = true) {
  hw.radio.set_crc_enable(false);
  hw.radio.set_cc1101_framing(true);
  hw.fifo_start = 0;
  hw.configure(false, rx_start);
}

// A packet whose first bytes are there when the loop runs
static void arrive(RadioHardware &hw, const Bytes &raw, uint8_t received_bytes = 1) {
  hw.packet = raw;
  hw.received_bytes = received_bytes;
  hw.irq = IRQ_SYNCWORD_VALID;
}

static void run_loop(RadioHardware &hw, uint32_t now) {
  LoopBlockingGuard clock{nullptr, nullptr, now};
  hw.radio.loop();
}

static void finish(RadioHardware &hw) {
  hw.irq |= IRQ_RX_DONE;
  hw.radio.loop();
}

// The CRC of 03 11 22 33 is F1 DA: polynomial 0x8005, starting with 0xFFFF
TEST(SX126xCC1101Framing, WhitensLengthPayloadAndCRC) {
  EXPECT_EQ(on_air(), (Bytes{0x03 ^ 0xFF, 0x11 ^ 0xE1, 0x22 ^ 0x1D, 0x33 ^ 0x9A, 0xF1 ^ 0xED, 0xDA ^ 0x85}));
}

TEST(SX126xCC1101Framing, KnowsTheSizeFromTheFirstByte) {
  EXPECT_EQ(cc1101_raw_size(0xFF ^ 0), 0u);
  EXPECT_EQ(cc1101_raw_size(0xFF ^ 1), 4u);
  EXPECT_EQ(cc1101_raw_size(0xFF ^ 63), 66u);
  EXPECT_EQ(cc1101_raw_size(0xFF ^ 64), 0u);
}

TEST(SX126xCC1101Framing, DecodesEveryLength) {
  for (size_t size = 1; size <= CC1101_MAX_PAYLOAD_SIZE; size++) {
    Bytes payload(size);
    for (size_t i = 0; i < size; i++)
      payload[i] = i * 7 + size;
    uint8_t raw[CC1101_RAW_SIZE]{};
    EXPECT_EQ(cc1101_encode(payload, raw), size + 3);
    ASSERT_EQ(cc1101_decode(raw), size);
    EXPECT_EQ(Bytes(raw, raw + size), payload);
  }
}

TEST(SX126xCC1101Framing, RejectsNoise) {
  Bytes flipped = received(on_air());
  flipped[2] ^= 0x04;
  EXPECT_EQ(cc1101_decode(flipped), 0u);
  Bytes empty_packet(CC1101_RAW_SIZE, 0xFF);  // Length 0
  EXPECT_EQ(cc1101_decode(empty_packet), 0u);
  Bytes too_long(CC1101_RAW_SIZE, 0x00);  // Length 255
  EXPECT_EQ(cc1101_decode(too_long), 0u);
  EXPECT_EQ(cc1101_decode({}), 0u);
}

TEST(SX126xCC1101Framing, ReadsAFixedLengthWithoutTheChipsCRCAndWhitening) {
  RadioHardware hw;
  use_cc1101_framing(hw);
  ASSERT_EQ(hw.packet_params.size(), 10u);
  EXPECT_EQ(hw.packet_params[6], 0x00);  // Fixed length
  EXPECT_EQ(hw.packet_params[7], CC1101_RAW_SIZE);
  EXPECT_EQ(hw.packet_params[8], 0x01);  // No CRC
  EXPECT_EQ(hw.packet_params[9], 0x00);  // No whitening
  EXPECT_EQ(hw.radio.get_max_packet_size(), CC1101_MAX_PAYLOAD_SIZE);
}

TEST(SX126xCC1101Framing, DeliversThePayloadWithTheLevelAtTheSyncWord) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  use_cc1101_framing(hw);
  hw.packet = received(on_air());
  hw.irq = IRQ_RX_DONE;
  hw.radio.loop();
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], PAYLOAD);
  EXPECT_FLOAT_EQ(listener.rssi, -20.0f);
}

TEST(SX126xCC1101Framing, DeliversTheLongestPacket) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  use_cc1101_framing(hw);
  const Bytes payload(CC1101_MAX_PAYLOAD_SIZE, 0x42);
  uint8_t raw[CC1101_RAW_SIZE];
  const size_t size = cc1101_encode(payload, raw);
  arrive(hw, {raw, raw + size});
  hw.radio.loop();
  finish(hw);
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], payload);
}

TEST(SX126xCC1101Framing, TheReceiveActionForgetsAnOldSyncWord) {
  RadioHardware hw;
  use_cc1101_framing(hw);
  hw.irq = IRQ_SYNCWORD_VALID;
  hw.radio.set_mode_rx();
  EXPECT_FALSE(hw.radio.is_receiving());
}

// The loop was so late that the chip received the first packet with the full length, and then another one
TEST(SX126xCC1101Framing, DeliversTheLastOfSeveralPacketsLikeOtherFormats) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  use_cc1101_framing(hw);
  hw.packet = received(on_air());
  hw.fifo_start = CC1101_RAW_SIZE;
  hw.irq = IRQ_SYNCWORD_VALID | IRQ_RX_DONE;
  hw.radio.loop();
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], PAYLOAD);
}

TEST(SX126xCC1101Framing, DropsNoiseAndKeepsListening) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  use_cc1101_framing(hw);
  hw.packet = Bytes(CC1101_RAW_SIZE, 0x5A);
  hw.irq = IRQ_RX_DONE;
  hw.radio.loop();
  EXPECT_TRUE(listener.packets.empty());
  hw.packet = received(on_air());
  hw.irq = IRQ_RX_DONE;
  hw.radio.loop();
  EXPECT_EQ(listener.packets.size(), 1u);
}

TEST(SX126xCC1101Framing, SendsOnlyThePacketThenReceivesTheFixedLengthAgain) {
  RadioHardware hw;
  use_cc1101_framing(hw);
  hw.clear_trace();
  Bytes lengths;
  hw.on_command = [&](uint8_t command) {
    if (command == RADIO_SET_PACKETPARAMS)
      lengths.push_back(hw.packet_params[7]);
  };
  EXPECT_EQ(hw.radio.transmit_packet(PAYLOAD.data(), PAYLOAD.size()), SX126xError::SX126X_ERROR_NONE);
  const Bytes packet = on_air();
  EXPECT_EQ(lengths, (Bytes{static_cast<uint8_t>(packet.size()), CC1101_RAW_SIZE}));
  Bytes expected{RADIO_WRITE_BUFFER, 0};
  expected.insert(expected.end(), packet.begin(), packet.end());
  EXPECT_NE(std::find(hw.transactions.begin(), hw.transactions.end(), expected), hw.transactions.end());
  EXPECT_NE(hw.dio1_mask & IRQ_SYNCWORD_VALID, 0);
}

TEST(SX126xCC1101Framing, RefusesAPacketTheReceiverCannotHold) {
  RadioHardware hw;
  use_cc1101_framing(hw);
  const Bytes too_long(CC1101_MAX_PAYLOAD_SIZE + 1);
  EXPECT_EQ(hw.radio.transmit_packet(too_long.data(), too_long.size()), SX126xError::SX126X_ERROR_INVALID_PARAMS);
}

// The lengths written to the chip while a packet arrives
static Bytes shortened_to(const RadioHardware &hw) {
  Bytes lengths;
  for (const auto &command : hw.transactions) {
    if (command.size() == 4 && command[0] == RADIO_WRITE_REGISTER &&
        ((command[1] << 8) | command[2]) == REG_RXTX_PAYLOAD_LENGTH)
      lengths.push_back(command[3]);
  }
  return lengths;
}

TEST(SX126xCC1101Framing, EndsReceptionWithThePacket) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  use_cc1101_framing(hw);
  hw.clear_trace();
  arrive(hw, on_air());
  hw.radio.loop();
  EXPECT_EQ(shortened_to(hw), Bytes{static_cast<uint8_t>(hw.packet.size())});
  // The addresses are not in the data sheet
  EXPECT_EQ(hw.transactions[2], (Bytes{RADIO_READ_REGISTER, 0x08, 0x03, 0, 0}));
  EXPECT_EQ(hw.transactions[4], (Bytes{RADIO_WRITE_REGISTER, 0x06, 0xBB, 6}));
  EXPECT_TRUE(listener.packets.empty());
  EXPECT_TRUE(hw.radio.is_receiving());

  finish(hw);
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], PAYLOAD);
  EXPECT_FALSE(hw.radio.is_receiving());
  // Ready for a packet of any length
  EXPECT_EQ(hw.packet_params[7], CC1101_RAW_SIZE);
  EXPECT_TRUE(hw.receiving);
}

TEST(SX126xCC1101Framing, ReadsAPacketThatIsAlreadyComplete) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  use_cc1101_framing(hw);
  hw.clear_trace();
  arrive(hw, received(on_air()), 6);
  hw.radio.loop();
  EXPECT_TRUE(shortened_to(hw).empty());
  for (const auto &command : hw.transactions)
    EXPECT_NE(command[0], RADIO_GET_RXBUFFERSTATUS);  // The chip only knows the size of packets that it completed
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], PAYLOAD);
  // The chip was still receiving, so it has to be started again
  EXPECT_FALSE(hw.radio.is_receiving());
  EXPECT_TRUE(hw.receiving);
  EXPECT_NE(hw.dio1_mask & IRQ_SYNCWORD_VALID, 0);
}

// The chip only stops at the new length if it is set before the last byte arrives
TEST(SX126xCC1101Framing, ReadsAPacketThatEndsWhileItsLengthIsSet) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  use_cc1101_framing(hw);
  arrive(hw, received(on_air()), 5);
  hw.on_command = [&](uint8_t command) {
    if (command == RADIO_WRITE_REGISTER)
      hw.received_bytes = 7;
  };
  hw.radio.loop();
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], PAYLOAD);
  EXPECT_FALSE(hw.radio.is_receiving());
}

TEST(SX126xCC1101Framing, WaitsForTheFirstByte) {
  RadioHardware hw;
  use_cc1101_framing(hw);
  hw.clear_trace();
  arrive(hw, on_air(), 0);
  unsigned reads = 0;
  hw.on_command = [&](uint8_t command) {
    if (command == RADIO_READ_REGISTER && ++reads == 3)
      hw.received_bytes = 1;
  };
  hw.radio.loop();
  EXPECT_EQ(shortened_to(hw), Bytes{6});
}

TEST(SX126xCC1101Framing, WaitsForTheFirstByteIfAnotherTaskRuns) {
  RadioHardware hw;
  use_cc1101_framing(hw);
  hw.clear_trace();
  arrive(hw, on_air(), 0);
  hw.on_command = [&](uint8_t command) {
    if (command == RADIO_READ_REGISTER && hw.received_bytes == 0) {
      delay(5);  // Longer than two bytes take
      hw.received_bytes = 1;
    }
  };
  hw.radio.loop();
  EXPECT_EQ(shortened_to(hw), Bytes{6});
}

TEST(SX126xCC1101Framing, StartsAgainAfterASyncWordInNoise) {
  const struct {
    const char *name;
    uint8_t first_byte;
    uint8_t received_bytes;
  } cases[] = {{"length 255", 0x00, 1}, {"length 0", 0xFF, 1}, {"no byte", 0xFC, 0}};
  for (const auto &noise : cases) {
    SCOPED_TRACE(noise.name);
    RadioHardware hw;
    use_cc1101_framing(hw);
    hw.clear_trace();
    arrive(hw, Bytes(CC1101_RAW_SIZE, noise.first_byte), noise.received_bytes);
    unsigned starts = 0;
    hw.on_command = [&](uint8_t command) { starts += command == RADIO_SET_RX; };
    hw.radio.loop();
    EXPECT_TRUE(shortened_to(hw).empty());
    EXPECT_EQ(starts, 1u);
    EXPECT_FALSE(hw.radio.is_receiving());
  }
}

// Reading the flags, clearing them, the pointer, the first byte, the new length and the pointer again
TEST(SX126xCC1101Framing, ABusFailureDoesNotLoseThePacket) {
  for (size_t command = 1; command <= 6; command++) {
    RadioHardware hw;
    PacketListener listener;
    hw.radio.register_listener(&listener);
    use_cc1101_framing(hw);
    hw.clear_trace();
    arrive(hw, received(on_air()));
    hw.fail_at = command;
    run_loop(hw, 1000);
    EXPECT_TRUE(hw.radio.status_has_warning()) << command;
    EXPECT_TRUE(hw.radio.is_receiving()) << command;
    hw.clear_trace();
    run_loop(hw, 1100);
    EXPECT_TRUE(hw.transactions.empty()) << command;  // A stuck BUSY line would cost 20 ms in every loop
    hw.irq |= IRQ_RX_DONE;
    run_loop(hw, 1300);
    EXPECT_EQ(listener.packets.size(), 1u) << command;
    EXPECT_FALSE(hw.radio.status_has_warning()) << command;
  }
}

TEST(SX126xCC1101Framing, TriesAgainToReadACompletePacket) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  use_cc1101_framing(hw);
  hw.clear_trace();
  arrive(hw, on_air(), 6);
  hw.fail_at = 5;  // The first command of the read, after the four that found the packet
  run_loop(hw, 1000);
  EXPECT_TRUE(hw.radio.status_has_warning());
  EXPECT_TRUE(hw.radio.is_receiving());
  hw.clear_trace();
  run_loop(hw, 1300);
  EXPECT_EQ(listener.packets.size(), 1u);
  EXPECT_FALSE(hw.radio.is_receiving());
}

// The second packet is at offset 66, which only the chip's buffer status gives
TEST(SX126xCC1101Framing, TriesAgainToReadAPacketThatTheChipEnded) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  use_cc1101_framing(hw);
  hw.clear_trace();
  hw.packet = received(on_air());
  hw.fifo_start = CC1101_RAW_SIZE;
  hw.irq = IRQ_SYNCWORD_VALID | IRQ_RX_DONE;
  hw.fail_at = 4;  // The first command of the read, after the IRQ was read twice and cleared
  run_loop(hw, 1000);
  EXPECT_TRUE(hw.radio.status_has_warning());
  hw.clear_trace();
  run_loop(hw, 1300);
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], PAYLOAD);
}

// The length write failed, so the chip goes on for the longest packet and the sync word flag is already cleared
TEST(SX126xCC1101Framing, ASendKeepsAPacketWhoseLengthWasNotSet) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  use_cc1101_framing(hw);
  hw.clear_trace();
  arrive(hw, received(on_air()));
  hw.fail_at = 5;  // Setting the length, after the IRQ, its clearing, the byte count and the first byte
  run_loop(hw, 1000);
  hw.received_bytes = 6;
  EXPECT_EQ(hw.radio.transmit_packet(PAYLOAD.data(), PAYLOAD.size()), SX126xError::SX126X_ERROR_BUSY);
  run_loop(hw, 1300);
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], PAYLOAD);
}

TEST(SX126xCC1101Framing, ConfiguresAgainIfTheRadioDoesNotStartAgain) {
  RadioHardware hw;
  use_cc1101_framing(hw);
  arrive(hw, on_air());
  hw.radio.loop();
  hw.on_command = [&](uint8_t command) {
    if (command == RADIO_SET_STANDBY)
      hw.fail_at = hw.transactions.size() + 1;
  };
  finish(hw);
  EXPECT_TRUE(hw.radio.status_has_warning());
  EXPECT_EQ(hw.radio.transmit_packet(PAYLOAD.data(), PAYLOAD.size()), SX126xError::SX126X_ERROR_NOT_READY);
}

TEST(SX126xCC1101Framing, ConfiguresAgainIfTheRadioDoesNotStartAgainAfterNoise) {
  RadioHardware hw;
  use_cc1101_framing(hw);
  hw.clear_trace();
  arrive(hw, Bytes(CC1101_RAW_SIZE, 0x00));
  hw.fail_at = 6;  // After standby, which follows the four commands that found the noise
  hw.radio.loop();
  EXPECT_TRUE(hw.radio.status_has_warning());
  EXPECT_EQ(hw.radio.transmit_packet(PAYLOAD.data(), PAYLOAD.size()), SX126xError::SX126X_ERROR_NOT_READY);
}

TEST(SX126xCC1101Framing, ClearsTheWarningWhenTheRadioAnswersAgain) {
  RadioHardware hw;
  use_cc1101_framing(hw);
  hw.clear_trace();
  arrive(hw, Bytes(CC1101_RAW_SIZE, 0x00));
  hw.fail_at = 2;
  run_loop(hw, 1000);
  EXPECT_TRUE(hw.radio.status_has_warning());
  hw.clear_trace();
  run_loop(hw, 1300);
  EXPECT_FALSE(hw.radio.status_has_warning());
}

TEST(SX126xCC1101Framing, DeliversAPacketThatASendFound) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  use_cc1101_framing(hw);
  hw.packet = on_air();
  hw.irq = IRQ_RX_DONE;
  EXPECT_EQ(hw.radio.transmit_packet(PAYLOAD.data(), PAYLOAD.size()), SX126xError::SX126X_ERROR_BUSY);
  hw.radio.loop();
  EXPECT_EQ(listener.packets.size(), 1u);
  EXPECT_TRUE(hw.receiving);
  EXPECT_EQ(hw.radio.transmit_packet(PAYLOAD.data(), PAYLOAD.size()), SX126xError::SX126X_ERROR_NONE);
}

// A short packet can end within one loop pass, while the chip still waits for the longest one
TEST(SX126xCC1101Framing, DeliversACompletePacketThatASendFoundBeforeTheLoop) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  use_cc1101_framing(hw);
  arrive(hw, received(on_air()), 6);
  EXPECT_EQ(hw.radio.transmit_packet(PAYLOAD.data(), PAYLOAD.size()), SX126xError::SX126X_ERROR_BUSY);
  hw.radio.loop();
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], PAYLOAD);
  EXPECT_TRUE(hw.receiving);
}

TEST(SX126xCC1101Framing, ASendEndsTheArrivingPacket) {
  RadioHardware hw;
  use_cc1101_framing(hw);
  arrive(hw, on_air());
  hw.radio.loop();
  EXPECT_TRUE(hw.radio.is_receiving());
  EXPECT_EQ(hw.radio.transmit_packet(PAYLOAD.data(), PAYLOAD.size()), SX126xError::SX126X_ERROR_NONE);
  EXPECT_FALSE(hw.radio.is_receiving());
}

static void use_plain_fsk(RadioHardware &hw) { hw.configure(false, true); }

TEST(SX126xCC1101Framing, SetsPacketParametersOutsideOfReceiveMode) {
  const struct {
    void (*setup)(RadioHardware &);
    Bytes expected;
  } cases[] = {
      {[](RadioHardware &hw) { use_cc1101_framing(hw); },
       {RADIO_SET_STANDBY, RADIO_CLR_IRQSTATUS, RADIO_SET_PACKETPARAMS, RADIO_SET_DIOIRQPARAMS,
        RADIO_SET_LORASYMBTIMEOUT, RADIO_SET_RX}},
      {use_plain_fsk, {RADIO_SET_DIOIRQPARAMS, RADIO_SET_LORASYMBTIMEOUT, RADIO_SET_RX}},
  };
  for (const auto &c : cases) {
    RadioHardware hw;
    c.setup(hw);
    Bytes commands;
    hw.on_command = [&](uint8_t command) { commands.push_back(command); };
    hw.radio.set_mode_rx();
    EXPECT_EQ(commands, c.expected);
  }
}

TEST(SX126xCC1101Framing, KeepsAPacketThatEndsWhileItsSyncWordIsCleared) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  use_cc1101_framing(hw);
  arrive(hw, on_air());
  hw.on_command = [&](uint8_t command) {
    if (command == RADIO_GET_IRQSTATUS && listener.packets.empty())
      hw.irq |= IRQ_RX_DONE;
  };
  hw.radio.loop();
  hw.on_command = nullptr;
  hw.radio.loop();
  EXPECT_EQ(listener.packets.size(), 1u);
}

// rx_start only says what the radio does after a send
TEST(SX126xCC1101Framing, KeepsReceivingAfterTheActionStartedIt) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  use_cc1101_framing(hw, false);
  hw.radio.set_mode_rx();
  arrive(hw, Bytes(CC1101_RAW_SIZE, 0x00));  // Noise
  hw.radio.loop();
  EXPECT_TRUE(hw.receiving);
  for (size_t packets = 1; packets <= 2; packets++) {
    arrive(hw, on_air());
    hw.radio.loop();
    finish(hw);
    EXPECT_EQ(listener.packets.size(), packets);
    EXPECT_TRUE(hw.receiving);
    EXPECT_EQ(hw.packet_params[7], CC1101_RAW_SIZE);
  }
}

TEST(SX126xCC1101Framing, StaysInTheModeOfAnAction) {
  RadioHardware hw;
  use_cc1101_framing(hw);
  hw.packet = received(on_air());
  for (const uint16_t irq : {IRQ_SYNCWORD_VALID, IRQ_RX_DONE}) {
    hw.radio.set_mode_rx();
    hw.irq = irq;
    hw.radio.set_mode_standby(STDBY_XOSC);
    hw.radio.loop();
    EXPECT_FALSE(hw.receiving);
    EXPECT_FALSE(hw.radio.is_receiving());
  }
}

TEST(SX126xCC1101Framing, RetuningOrReceivingAgainUndoesTheShorterLength) {
  void (*const actions[])(SX126x &) = {
      [](SX126x &radio) { radio.retune(868300000); },
      [](SX126x &radio) { radio.set_mode_rx(); },
  };
  for (const auto action : actions) {
    RadioHardware hw;
    use_cc1101_framing(hw);
    arrive(hw, on_air());
    hw.radio.loop();
    hw.packet_params.clear();
    action(hw.radio);
    ASSERT_EQ(hw.packet_params.size(), 10u);
    EXPECT_EQ(hw.packet_params[7], CC1101_RAW_SIZE);
    EXPECT_FALSE(hw.radio.is_receiving());
  }
}

TEST(SX126xCC1101Framing, RetuningKeepsACompletePacket) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  use_cc1101_framing(hw);
  arrive(hw, received(on_air()), 6);
  hw.radio.retune(868500000);
  hw.radio.loop();
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], PAYLOAD);
  EXPECT_TRUE(hw.receiving);
}

TEST(SX126xCC1101Framing, ConfiguringForgetsAnArrivingPacket) {
  RadioHardware hw;
  use_cc1101_framing(hw);
  arrive(hw, on_air());
  hw.radio.loop();
  EXPECT_TRUE(hw.radio.is_receiving());
  hw.radio.configure();
  EXPECT_FALSE(hw.radio.is_receiving());
}

TEST(SX126xCC1101Framing, AnArrivingPacketIsNoNoise) {
  RadioHardware hw;
  use_cc1101_framing(hw);
  hw.rssi_inst = 221;
  EXPECT_FLOAT_EQ(hw.radio.get_rssi_instant(), -110.5f);
  arrive(hw, on_air());
  hw.radio.loop();
  EXPECT_TRUE(std::isnan(hw.radio.get_rssi_instant()));
}

// A lambda can change settings that the validation rejects together
TEST(SX126xCC1101Framing, ReplacesTheSettingsOfTheChip) {
  RadioHardware hw;
  hw.radio.set_cc1101_framing(true);
  hw.radio.set_crc_enable(true);
  hw.radio.set_whitening_enable(true);
  hw.configure(false, true, true);  // With a payload_length
  EXPECT_EQ(hw.packet_params[7], CC1101_RAW_SIZE);
  EXPECT_EQ(hw.packet_params[8], 0x01);  // No CRC
  EXPECT_EQ(hw.packet_params[9], 0x00);  // No whitening
  EXPECT_EQ(hw.radio.get_max_packet_size(), CC1101_MAX_PAYLOAD_SIZE);
  EXPECT_EQ(hw.radio.transmit_packet(PAYLOAD.data(), 2), SX126xError::SX126X_ERROR_NONE);
}

TEST(SX126xCC1101Framing, IsNotUsedWithLoRa) {
  RadioHardware hw;
  hw.radio.set_cc1101_framing(true);
  hw.configure(true, true);
  EXPECT_EQ(hw.radio.get_max_packet_size(), SX126X_MAX_PACKET_SIZE);
  EXPECT_EQ(hw.dio1_mask & IRQ_SYNCWORD_VALID, 0);
}

TEST(SX126xCC1101Framing, OtherPacketsDoNotSignalTheirSyncWord) {
  RadioHardware hw;
  hw.configure(false, true);
  EXPECT_EQ(hw.dio1_mask & IRQ_SYNCWORD_VALID, 0);
  RadioHardware cc1101;
  use_cc1101_framing(cc1101);
  EXPECT_NE(cc1101.dio1_mask & IRQ_SYNCWORD_VALID, 0);
}

}  // namespace esphome::sx126x::testing
