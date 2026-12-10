#include "lr2021_test_helpers.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace esphome::lr2021::testing {

TEST(LR2021Setup, ConfiguresAndReceives) {
  RadioHardware hw;
  hw.configure();
  ASSERT_FALSE(hw.radio.is_failed());
  EXPECT_EQ(hw.resets, 1u);
  EXPECT_TRUE(hw.receiving);
  EXPECT_EQ(hw.frequency, 917000000u);
  EXPECT_EQ(hw.calibrations, (std::vector<uint32_t>{916000000}));
  EXPECT_TRUE(hw.dio_mask & IRQ_RX_DONE);
  const Command *rx = hw.last(CMD_SET_RX);
  ASSERT_NE(rx, nullptr);
  EXPECT_EQ(rx->params, (std::vector<uint8_t>{0x00, 0x00, 0x00}));
}

TEST(LR2021Setup, MissingChipFails) {
  RadioHardware hw;
  hw.present = false;
  hw.configure();
  EXPECT_TRUE(hw.radio.is_failed());
  EXPECT_FALSE(hw.sent(CMD_SET_RX));
}

TEST(LR2021Setup, OscillatorThatDoesNotStartFails) {
  RadioHardware hw;
  hw.calibration_errors = ERROR_HF_XOSC_START | 0x2080;
  hw.configure();
  EXPECT_TRUE(hw.radio.is_failed());
  // Only a saturated receiver is worth calibrating again
  EXPECT_EQ(hw.calibrations.size(), 1u);
}

TEST(LR2021Setup, OscillatorErrorAloneFails) {
  RadioHardware hw;
  hw.calibration_errors = ERROR_HF_XOSC_START;
  hw.configure();
  EXPECT_TRUE(hw.radio.is_failed());
  EXPECT_EQ(hw.calibrations.size(), 1u);
}

TEST(LR2021Setup, StartupCalibrationErrorFails) {
  RadioHardware hw;
  hw.startup_errors = 1 << 5;  // PLL
  hw.configure();
  EXPECT_TRUE(hw.radio.is_failed());
  EXPECT_FALSE(hw.sent(CMD_SET_RX));
}

TEST(LR2021Setup, RejectedCommandFails) {
  RadioHardware hw;
  hw.on_command = [&hw](uint16_t opcode) {
    if (opcode == CMD_SET_LORA_SYNCWORD) {
      hw.irq |= IRQ_CMD_ERROR;
    }
  };
  hw.configure();
  EXPECT_TRUE(hw.radio.is_failed());
}

TEST(LR2021Setup, RejectedRxFails) {
  RadioHardware hw;
  hw.on_command = [&hw](uint16_t opcode) {
    if (opcode == CMD_SET_RX) {
      hw.irq |= IRQ_CMD_ERROR;
    }
  };
  hw.configure();
  EXPECT_TRUE(hw.radio.is_failed());
}

TEST(LR2021Setup, TcxoDelayCountsClockCycles) {
  RadioHardware hw;
  hw.radio.set_tcxo_delay(5000);
  hw.configure();
  const Command *tcxo = hw.last(CMD_SET_TCXO_MODE);
  ASSERT_NE(tcxo, nullptr);
  // 5 ms of the 32 MHz clock
  EXPECT_EQ(tcxo->params, (std::vector<uint8_t>{TCXO_CTRL_1_6V, 0x00, 0x02, 0x71, 0x00}));
}

TEST(LR2021Setup, LoRaSyncValueLongerThanTwoBytesFails) {
  RadioHardware hw;
  hw.radio.set_sync_value({0x12, 0x34, 0x56});
  hw.configure();
  EXPECT_TRUE(hw.radio.is_failed());
  EXPECT_EQ(hw.resets, 0u);
}

TEST(LR2021Setup, FskBandwidthWithLoRaFails) {
  RadioHardware hw;
  hw.radio.set_bandwidth(LR2021_BW_238100);
  hw.configure();
  EXPECT_TRUE(hw.radio.is_failed());
}

TEST(LR2021Setup, SaturationIsCalibratedAgain) {
  RadioHardware hw;
  hw.calibration_errors = ERROR_SRC_SATURATION_CALIB;
  hw.configure();
  EXPECT_TRUE(hw.radio.is_failed());
  EXPECT_EQ(hw.calibrations.size(), 3u);
}

TEST(LR2021Setup, LoRaSyncWordTakesTheSX126xForm) {
  const std::vector<std::pair<std::vector<uint8_t>, uint8_t>> cases = {
      {{}, 0x12}, {{0x34}, 0x34}, {{0x34, 0x44}, 0x34}, {{0x14, 0x24}, 0x12}};
  for (const auto &[value, word] : cases) {
    RadioHardware hw;
    hw.radio.set_sync_value(value);
    hw.configure();
    const Command *sync = hw.last(CMD_SET_LORA_SYNCWORD);
    ASSERT_NE(sync, nullptr);
    EXPECT_EQ(sync->params, (std::vector<uint8_t>{word}));
  }
}

TEST(LR2021Setup, FskPacketParameters) {
  RadioHardware hw;
  hw.radio.set_preamble_detect(2);
  hw.radio.set_crc_inverted(true);
  hw.radio.set_crc_size(2);
  hw.configure(false);
  ASSERT_FALSE(hw.radio.is_failed());
  const Command *params = hw.last(CMD_SET_GFSK_PACKET_PARAMS);
  ASSERT_NE(params, nullptr);
  // 64 preamble bits, detection of 16, variable 8 bit length, up to 255 bytes, CRC of 2 bytes inverted
  EXPECT_EQ(params->params, (std::vector<uint8_t>{0x00, 0x40, 0x10, GFSK_PACKET_VARIABLE_8BIT, 0x00, 0xFF, 0xA0}));
  const Command *sync = hw.last(CMD_SET_GFSK_SYNCWORD);
  ASSERT_NE(sync, nullptr);
  EXPECT_EQ(sync->params, (std::vector<uint8_t>{0, 0, 0, 0, 0, 0, 0x2D, 0xD4, 0x80 | 16}));
}

TEST(LR2021Receive, DeliversAPacket) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  hw.configure();
  hw.receive({0x11, 0x22, 0x33});
  hw.radio.loop();
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], (std::vector<uint8_t>{0x11, 0x22, 0x33}));
  EXPECT_FLOAT_EQ(listener.rssi, -80.0f);
  EXPECT_FLOAT_EQ(listener.snr, 10.0f);
  EXPECT_EQ(hw.irq, 0u);
  EXPECT_TRUE(hw.receiving);
}

TEST(LR2021Receive, RejectedRxAfterAPacketNeedsConfiguration) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  hw.configure();
  hw.on_command = [&hw](uint16_t opcode) {
    if (opcode == CMD_SET_RX) {
      hw.irq |= IRQ_CMD_ERROR;
    }
  };
  hw.receive({0x11, 0x22, 0x33});
  hw.radio.loop();
  EXPECT_EQ(listener.packets.size(), 1u);
  EXPECT_TRUE(hw.radio.status_has_warning());
  EXPECT_EQ(hw.radio.transmit_packet({0x01}), LR2021Error::LR2021_ERROR_NOT_READY);
}

TEST(LR2021Receive, DropsBytesLeftBehindAPacket) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  hw.configure();
  hw.receive({0x11, 0x22});
  hw.rx_fifo.push_back(0x99);
  hw.radio.loop();
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], (std::vector<uint8_t>{0x11, 0x22}));
  EXPECT_TRUE(hw.rx_fifo.empty());
}

TEST(LR2021Receive, ReceivesOnePacketAtATime) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  hw.configure();
  EXPECT_TRUE(hw.rx_single);
  hw.receive({0x11, 0x22});
  hw.receive({0x33, 0x44, 0x55});
  hw.radio.loop();
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], (std::vector<uint8_t>{0x11, 0x22}));
  EXPECT_TRUE(hw.receiving);
  hw.receive({0x66});
  hw.radio.loop();
  ASSERT_EQ(listener.packets.size(), 2u);
  EXPECT_EQ(listener.packets[1], (std::vector<uint8_t>{0x66}));
}

TEST(LR2021Receive, ListensAgainAfterAFailedPacket) {
  RadioHardware hw;
  hw.configure();
  hw.receive({0x11, 0x22});
  hw.irq |= IRQ_LORA_HEADER_ERROR;
  hw.radio.loop();
  EXPECT_TRUE(hw.rx_fifo.empty());
  EXPECT_TRUE(hw.receiving);
}

TEST(LR2021Receive, ListensAgainAfterAHeaderError) {
  RadioHardware hw;
  hw.configure();
  // The radio stays in RX after a LoRa header error
  hw.irq |= IRQ_PREAMBLE_DETECTED | IRQ_LORA_HEADER_ERROR;
  hw.radio.loop();
  EXPECT_FALSE(hw.radio.status_has_warning());
  EXPECT_TRUE(hw.receiving);
  EXPECT_EQ(hw.irq, 0u);
}

TEST(LR2021Receive, DeliversAPacketOnceWhenTheCleanupFails) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  hw.configure();
  hw.receive({0x11, 0x22});
  hw.on_command = [&hw](uint16_t opcode) {
    if (opcode == CMD_CLEAR_RX_FIFO) {
      hw.busy.level = true;
    }
  };
  hw.radio.loop();
  hw.on_command = nullptr;
  hw.busy.level = false;
  hw.radio.loop();
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], (std::vector<uint8_t>{0x11, 0x22}));
}

TEST(LR2021Receive, FailedCrcClearsTheFifo) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  hw.configure();
  hw.receive({0x11, 0x22});
  hw.irq |= IRQ_CRC_ERROR;
  hw.radio.loop();
  EXPECT_TRUE(listener.packets.empty());
  EXPECT_TRUE(hw.rx_fifo.empty());
  EXPECT_EQ(hw.irq, 0u);
}

TEST(LR2021Transmit, SendsAndListensAgain) {
  RadioHardware hw;
  hw.configure();
  hw.clear_trace();
  EXPECT_EQ(hw.radio.transmit_packet({0x01, 0x02, 0x03}), LR2021Error::LR2021_ERROR_NONE);
  EXPECT_EQ(hw.sends, 1u);
  EXPECT_EQ(hw.tx_fifo, (std::vector<uint8_t>{0x01, 0x02, 0x03}));
  // The FIFO appends, so it is cleared before the write
  const auto ops = hw.opcodes();
  const auto clear = std::find(ops.begin(), ops.end(), CMD_CLEAR_TX_FIFO);
  const auto write = std::find(ops.begin(), ops.end(), CMD_WRITE_TX_FIFO);
  ASSERT_NE(clear, ops.end());
  EXPECT_LT(clear, write);
  EXPECT_TRUE(hw.receiving);
  EXPECT_FALSE(hw.radio.is_transmitting());
}

TEST(LR2021Transmit, WaitsForTheTcxoAfterSleep) {
  RadioHardware hw;
  hw.radio.set_tcxo_delay(40000);
  hw.configure(true, false);
  // The chip holds BUSY while the TCXO starts
  uint32_t busy_until = 0;
  hw.busy.on_read = [&busy_until]() { return millis() < busy_until; };
  hw.on_command = [&hw, &busy_until](uint16_t opcode) {
    if (opcode == CMD_SET_STANDBY && hw.commands.back().params[0] == STDBY_XOSC) {
      busy_until = millis() + 40;
    }
  };
  EXPECT_EQ(hw.radio.transmit_packet({0x01}), LR2021Error::LR2021_ERROR_NONE);
  EXPECT_EQ(hw.sends, 1u);
}

TEST(LR2021Transmit, TimeoutCoversTheTimeOnAir) {
  RadioHardware hw;
  hw.radio.set_spreading_factor(12);
  hw.radio.set_bandwidth(LR2021_BW_7810);
  hw.configure();
  EXPECT_EQ(hw.radio.transmit_packet({0x01}), LR2021Error::LR2021_ERROR_NONE);
  const Command *tx = hw.last(CMD_SET_TX);
  ASSERT_NE(tx, nullptr);
  // In 32.768 kHz ticks: 4 s plus the 255 byte packet's 151 s
  const uint32_t ticks = (tx->params[0] << 16) | (tx->params[1] << 8) | tx->params[2];
  EXPECT_EQ(ticks, uint32_t(uint64_t(4000 + 150612) * 32768 / 1000));
}

TEST(LR2021Transmit, KeepsAReceivedPacket) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  hw.configure();
  hw.receive({0x11});
  EXPECT_EQ(hw.radio.transmit_packet({0x01}), LR2021Error::LR2021_ERROR_BUSY);
  EXPECT_EQ(hw.sends, 0u);
  hw.radio.loop();
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], (std::vector<uint8_t>{0x11}));
  EXPECT_TRUE(hw.receiving);
  EXPECT_EQ(hw.radio.transmit_packet({0x01}), LR2021Error::LR2021_ERROR_NONE);
}

TEST(LR2021Transmit, RejectsAWrongLength) {
  RadioHardware hw;
  hw.configure();
  EXPECT_EQ(hw.radio.transmit_packet(nullptr, 0), LR2021Error::LR2021_ERROR_INVALID_PARAMS);
  EXPECT_EQ(hw.sends, 0u);
}

TEST(LR2021Transmit, RejectedSendNeedsConfiguration) {
  RadioHardware hw;
  hw.configure();
  hw.on_command = [&hw](uint16_t opcode) {
    if (opcode == CMD_SET_TX) {
      hw.irq |= IRQ_CMD_ERROR;
    }
  };
  EXPECT_EQ(hw.radio.transmit_packet({0x01}), LR2021Error::LR2021_ERROR_NOT_READY);
  EXPECT_TRUE(hw.radio.status_has_warning());
  EXPECT_FALSE(hw.radio.is_transmitting());
}

TEST(LR2021Transmit, RejectedRxAfterASendNeedsConfiguration) {
  RadioHardware hw;
  hw.configure();
  hw.on_command = [&hw](uint16_t opcode) {
    if (opcode == CMD_SET_RX) {
      hw.irq |= IRQ_CMD_ERROR;
    }
  };
  EXPECT_EQ(hw.radio.transmit_packet({0x01}), LR2021Error::LR2021_ERROR_NONE);
  EXPECT_EQ(hw.sends, 1u);
  EXPECT_TRUE(hw.radio.status_has_warning());
  EXPECT_EQ(hw.radio.transmit_packet({0x01}), LR2021Error::LR2021_ERROR_NOT_READY);
}

TEST(LR2021Retune, MovesWithoutConfiguring) {
  RadioHardware hw;
  hw.configure();
  hw.rx_fifo.push_back(0x99);  // The start of a packet cut off by the move
  hw.clear_trace();
  hw.radio.retune(917400000);
  EXPECT_EQ(hw.frequency, 917400000u);
  EXPECT_TRUE(hw.receiving);
  EXPECT_TRUE(hw.rx_fifo.empty());
  EXPECT_EQ(hw.calibrations.size(), 1u);
  EXPECT_EQ(hw.resets, 1u);
  EXPECT_FALSE(hw.sent(CMD_SET_PACKET_TYPE));
}

TEST(LR2021Retune, RejectedFrequencyNeedsConfiguration) {
  RadioHardware hw;
  hw.configure();
  hw.on_command = [&hw](uint16_t opcode) {
    if (opcode == CMD_SET_RF_FREQUENCY) {
      hw.irq |= IRQ_CMD_ERROR;
    }
  };
  hw.radio.retune(917400000);
  EXPECT_TRUE(hw.radio.status_has_warning());
  EXPECT_EQ(hw.radio.transmit_packet({0x01}), LR2021Error::LR2021_ERROR_NOT_READY);
}

TEST(LR2021Retune, RejectedRxNeedsConfiguration) {
  RadioHardware hw;
  hw.configure();
  hw.on_command = [&hw](uint16_t opcode) {
    if (opcode == CMD_SET_RX) {
      hw.irq |= IRQ_CMD_ERROR;
    }
  };
  hw.radio.retune(917400000);
  EXPECT_TRUE(hw.radio.status_has_warning());
  EXPECT_EQ(hw.radio.transmit_packet({0x01}), LR2021Error::LR2021_ERROR_NOT_READY);
}

TEST(LR2021Retune, CalibratesAfterALongMove) {
  RadioHardware hw;
  hw.configure();
  hw.radio.retune(868000000);
  EXPECT_EQ(hw.calibrations, (std::vector<uint32_t>{916000000, 868000000}));
  EXPECT_EQ(hw.frequency, 868000000u);
}

TEST(LR2021Retune, KeepsAReceivedPacket) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  hw.configure();
  hw.receive({0x11});
  hw.radio.retune(917400000);
  hw.radio.loop();
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], (std::vector<uint8_t>{0x11}));
}

TEST(LR2021Mode, ListeningAgainDropsAnAbandonedPacket) {
  RadioHardware hw;
  hw.configure();
  hw.rx_fifo = {0x11, 0x22};
  hw.irq = IRQ_PREAMBLE_DETECTED | IRQ_SYNC_HEADER_VALID;
  hw.radio.set_mode_standby(STDBY_XOSC);
  hw.radio.set_mode_rx();
  EXPECT_TRUE(hw.rx_fifo.empty());
  EXPECT_EQ(hw.irq, 0u);
  EXPECT_TRUE(hw.receiving);
}

TEST(LR2021Mode, ListeningAgainKeepsAReceivedPacket) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  hw.configure();
  hw.receive({0x11, 0x22});
  hw.radio.set_mode_standby(STDBY_XOSC);
  hw.radio.set_mode_rx();
  hw.radio.loop();
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], (std::vector<uint8_t>{0x11, 0x22}));
}

TEST(LR2021Mode, ListeningAgainWaitsForAReceivedPacketToBeRead) {
  RadioHardware hw;
  PacketListener listener;
  hw.radio.register_listener(&listener);
  hw.configure();
  hw.receive({0x11, 0x22});
  hw.radio.set_mode_standby(STDBY_XOSC);
  hw.radio.set_mode_rx();
  EXPECT_FALSE(hw.receiving);
  EXPECT_TRUE(hw.radio.is_receiving());
  hw.radio.loop();
  ASSERT_EQ(listener.packets.size(), 1u);
  EXPECT_EQ(listener.packets[0], (std::vector<uint8_t>{0x11, 0x22}));
  EXPECT_TRUE(hw.receiving);
}

TEST(LR2021Mode, ReceivingFollowsAnRxAction) {
  RadioHardware hw;
  hw.configure(true, false);
  hw.radio.set_mode_rx();
  hw.irq = IRQ_SYNC_HEADER_VALID;
  EXPECT_TRUE(hw.radio.is_receiving());
}

TEST(LR2021Mode, RejectedRxNeedsConfiguration) {
  RadioHardware hw;
  hw.configure(true, false);
  hw.on_command = [&hw](uint16_t opcode) {
    if (opcode == CMD_SET_RX) {
      hw.irq |= IRQ_CMD_ERROR;
    }
  };
  hw.radio.set_mode_rx();
  EXPECT_TRUE(hw.radio.status_has_warning());
  EXPECT_EQ(hw.radio.transmit_packet({0x01}), LR2021Error::LR2021_ERROR_NOT_READY);
}

TEST(LR2021Mode, EarlierRejectionDoesNotFailAModeChange) {
  RadioHardware hw;
  hw.configure();
  hw.irq |= IRQ_CMD_ERROR;
  hw.radio.set_mode_standby(STDBY_RC);
  EXPECT_FALSE(hw.radio.status_has_warning());
}

TEST(LR2021Mode, IrqPinHighInSleepDoesNotWakeTheRadio) {
  RadioHardware hw;
  hw.configure(true, false);
  hw.clear_trace();
  // DIO5's sleep pull-up
  hw.irq_pin.on_read = []() { return true; };
  hw.radio.loop();
  EXPECT_TRUE(hw.commands.empty());
}

TEST(LR2021Mode, NotReceivingAfterASleepAction) {
  RadioHardware hw;
  hw.configure();
  hw.radio.set_mode_sleep(false);
  hw.clear_trace();
  EXPECT_FALSE(hw.radio.is_receiving());
  EXPECT_TRUE(std::isnan(hw.radio.get_rssi_instant()));
  EXPECT_TRUE(hw.commands.empty());  // A sleeping radio is not woken to ask
}

TEST(LR2021Profile, StartupSettingsResetTheRadio) {
  RadioHardware hw;
  hw.configure();
  hw.radio.set_regulator(REGULATOR_DCDC);
  hw.radio.configure();
  EXPECT_EQ(hw.resets, 2u);
  ASSERT_NE(hw.last(CMD_SET_REG_MODE), nullptr);
  EXPECT_EQ(hw.last(CMD_SET_REG_MODE)->params, (std::vector<uint8_t>{REGULATOR_DCDC}));
}

TEST(LR2021Profile, SwitchesModulationWithoutAReset) {
  RadioHardware hw;
  PacketListener owner;
  hw.configure();
  RadioProfile fsk = hw.radio.get_requested_profile();
  fsk.modulation = PACKET_TYPE_GFSK;
  fsk.bandwidth = LR2021_BW_238100;
  fsk.bitrate = 100000;
  fsk.deviation = 50000;
  const std::vector<uint8_t> sync{0x2D, 0xD4};
  fsk.set_sync_value(sync);
  ASSERT_TRUE(hw.radio.apply_profile(&fsk, &owner));
  EXPECT_EQ(hw.resets, 1u);
  ASSERT_NE(hw.last(CMD_SET_PACKET_TYPE), nullptr);
  EXPECT_EQ(hw.last(CMD_SET_PACKET_TYPE)->params, (std::vector<uint8_t>{PACKET_TYPE_GFSK}));
  hw.receive({0x42});
  hw.radio.loop();
  EXPECT_EQ(owner.packets.size(), 1u);
  ASSERT_TRUE(hw.radio.apply_profile(nullptr, nullptr));
  EXPECT_EQ(hw.last(CMD_SET_PACKET_TYPE)->params, (std::vector<uint8_t>{PACKET_TYPE_LORA}));
  EXPECT_EQ(hw.resets, 1u);
}

TEST(LR2021Sleep, ColdSleepIsConfiguredAgainOnWaking) {
  RadioHardware hw;
  hw.configure();
  hw.radio.set_mode_sleep(true);
  EXPECT_FALSE(hw.receiving);
  hw.radio.set_mode_rx();
  EXPECT_EQ(hw.resets, 2u);
  EXPECT_TRUE(hw.receiving);
}

TEST(LR2021Rssi, ReadsTheChannelPower) {
  RadioHardware hw;
  hw.configure();
  EXPECT_FLOAT_EQ(hw.radio.get_rssi_instant(), -100.0f);
}

}  // namespace esphome::lr2021::testing
