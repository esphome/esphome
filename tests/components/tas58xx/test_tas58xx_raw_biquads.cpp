#include <array>
#include <tuple>
#include <vector>

#include "common.h"
#include "esphome/components/switch/switch.h"

namespace esphome::tas58xx::testing {

static constexpr std::array<uint32_t, 5> WORDS_A{0x07FB2FA0, 0xF00E1A3C, 0x07F6BBBD, 0x0FF1E5C4, 0xF80E14A4};
static constexpr std::array<uint32_t, 5> WORDS_B{0x08000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000};
static constexpr std::array<uint8_t, 20> BYTES_A{0x07, 0xFB, 0x2F, 0xA0, 0xF0, 0x0E, 0x1A, 0x3C, 0x07, 0xF6,
                                                 0xBB, 0xBD, 0x0F, 0xF1, 0xE5, 0xC4, 0xF8, 0x0E, 0x14, 0xA4};

// The 20 bytes in DSP memory from book 0xAA, page, register, continuing at 0x08 of the next page past 0x7F
static std::array<uint8_t, 20> biquad_at(DspBus &bus, uint8_t page, uint8_t reg) {
  std::array<uint8_t, 20> bytes{};
  for (auto &byte : bytes) {
    if (reg == 0x80) {
      page++;
      reg = 0x08;
    }
    byte = bus.at(EQ_BOOK, page, reg++);
  }
  return bytes;
}

// The amplifier writes the mixer when audio starts, then its loop() writes the EQ
static void start_audio(Amp &amp) { amp.amp.on_audio_started(); }

TEST(TAS58xxRawBiquads, Tas5805mAddresses) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);       // BQ1 left and right
  amp.amp.add_raw_biquad(5, NO_BQ, WORDS_A);   // BQ6 left: crosses from page 0x24 to 0x25
  amp.amp.add_raw_biquad(NO_BQ, 14, WORDS_A);  // BQ15 right
  amp.setup();
  start_audio(amp);
  amp.loop_until_idle();

  EXPECT_EQ(biquad_at(amp.bus, 0x24, 0x18), BYTES_A);
  EXPECT_EQ(biquad_at(amp.bus, 0x26, 0x54), BYTES_A);
  EXPECT_EQ(biquad_at(amp.bus, 0x24, 0x7C), BYTES_A);
  EXPECT_EQ(amp.bus.at(EQ_BOOK, 0x25, 0x08), 0xF0);  // the fifth byte starts the next page
  // BQ15 right: offset 0x10 + 29 * 20 = 596, page 0x24 + 4, register 0x08 + 116
  EXPECT_EQ(biquad_at(amp.bus, 0x28, 0x7C), BYTES_A);
  EXPECT_EQ(amp.bus.at(0, 0, 0x66), 0x08);
  EXPECT_FALSE(amp.amp.eq_pending());
}

TEST(TAS58xxRawBiquads, Tas5825mAddresses) {
  Amp amp(&TAS5825M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  start_audio(amp);
  amp.loop_until_idle();

  EXPECT_EQ(biquad_at(amp.bus, 0x01, 0x30), BYTES_A);
  EXPECT_EQ(biquad_at(amp.bus, 0x03, 0x6C), BYTES_A);
  // Gang EQ and Bypass EQ both false; register 0x66 (GPIO_OUT_INV) is never written
  for (uint8_t reg = 0x28; reg < 0x30; reg++)
    EXPECT_EQ(amp.bus.at(0x8C, 0x0B, reg), 0) << int(reg);
  for (const auto &write : amp.bus.writes)
    EXPECT_FALSE(write.book == 0 && write.page == 0 && write.reg == 0x66);
}

TEST(TAS58xxRawBiquads, PageCrossingWriteIsTwoWrites) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(5, NO_BQ, WORDS_A);
  amp.setup();
  start_audio(amp);
  amp.loop_until_idle();

  std::vector<DspBus::Write> eq;
  for (const auto &write : amp.bus.writes) {
    if (write.book == EQ_BOOK)
      eq.push_back(write);
  }
  ASSERT_EQ(eq.size(), 2u);
  EXPECT_EQ(eq[0].page, 0x24);
  EXPECT_EQ(eq[0].reg, 0x7C);
  EXPECT_EQ(eq[0].bytes.size(), 4u);
  EXPECT_EQ(eq[1].page, 0x25);
  EXPECT_EQ(eq[1].reg, 0x08);
  EXPECT_EQ(eq[1].bytes.size(), 16u);
  // Back on book 0 page 0
  EXPECT_EQ(amp.bus.book, 0);
  EXPECT_EQ(amp.bus.page, 0);
}

TEST(TAS58xxRawBiquads, WriteSpanningThreePagesStartsEachLaterPageAtTheFirstDataRegister) {
  Amp amp(&TAS5805M_MODEL);
  amp.setup();
  std::array<uint8_t, 130> data{};
  ASSERT_TRUE(amp.amp.write_dsp_bytes(EQ_BOOK, 0x24, 0x7C, data.data(), data.size()));
  ASSERT_EQ(amp.bus.writes.size(), 3u);
  EXPECT_EQ(amp.bus.writes[0].page, 0x24);
  EXPECT_EQ(amp.bus.writes[0].reg, 0x7C);
  EXPECT_EQ(amp.bus.writes[0].bytes.size(), 4u);
  EXPECT_EQ(amp.bus.writes[1].page, 0x25);
  EXPECT_EQ(amp.bus.writes[1].reg, 0x08);
  EXPECT_EQ(amp.bus.writes[1].bytes.size(), 120u);
  EXPECT_EQ(amp.bus.writes[2].page, 0x26);
  EXPECT_EQ(amp.bus.writes[2].reg, 0x08);
  EXPECT_EQ(amp.bus.writes[2].bytes.size(), 6u);
}

// Every DSP write starts on a data register (0x08 to 0x7F), clear of Page Select at 0x00
TEST(TAS58xxRawBiquads, ModelRegistersAreDataRegisters) {
  for (const ModelInfo *model : {&TAS5805M_MODEL, &TAS5825M_MODEL}) {
    for (const uint8_t reg : {model->mixer_register, model->biquad_register, model->eq_control_register}) {
      EXPECT_GE(reg, 0x08) << int(reg);
      EXPECT_LT(reg, 0x80) << int(reg);
    }
  }
}

TEST(TAS58xxRawBiquads, MixerFirstThenEqControlThenBiquads) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  // Before audio starts the mixer is pending: loop() writes nothing and turns itself off
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 0u);
  EXPECT_TRUE(amp.amp.eq_pending());

  start_audio(amp);
  amp.loop_until_idle();
  std::vector<std::tuple<uint8_t, uint8_t, uint8_t>> order;
  for (const auto &write : amp.bus.writes) {
    if (write.reg != DEVICE_CTRL_2)
      order.emplace_back(write.book, write.page, write.reg);
  }
  ASSERT_EQ(order.size(), 6u);
  EXPECT_EQ(order[0], std::make_tuple(0x8C, 0x29, 0x18));         // mixer
  EXPECT_EQ(order[1], std::make_tuple(0x00, 0x00, 0x66));         // EQ control
  EXPECT_EQ(order[2], std::make_tuple(0x00, 0x00, BQ_WR_CTRL1));  // set, then cleared
  EXPECT_EQ(order[3], std::make_tuple(0x00, 0x00, BQ_WR_CTRL1));
  EXPECT_EQ(amp.bus.at(0, 0, BQ_WR_CTRL1), 0);
  EXPECT_EQ(order[4], std::make_tuple(EQ_BOOK, 0x24, 0x18));
  EXPECT_EQ(order[5], std::make_tuple(EQ_BOOK, 0x26, 0x54));
}

TEST(TAS58xxRawBiquads, NoBiquadWhileEqControlFails) {
  Amp amp(&TAS5825M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  amp.bus.fail_eq_control = true;
  start_audio(amp);
  amp.loop_until_idle();

  EXPECT_EQ(amp.bus.eq_writes(), 0u);
  EXPECT_TRUE(amp.amp.eq_pending());
  EXPECT_TRUE(amp.amp.status_has_warning());
  EXPECT_TRUE(amp.amp.eq_force_mute());
  EXPECT_TRUE(amp.bus.chip_muted());
  EXPECT_EQ(amp.bus.book, 0);  // back on book 0 page 0 after the failure
  EXPECT_EQ(amp.bus.page, 0);

  // update() retries once the bus works again
  amp.bus.fail_eq_control = false;
  amp.amp.update();
  amp.loop_until_idle();
  EXPECT_FALSE(amp.amp.eq_pending());
  EXPECT_FALSE(amp.amp.status_has_warning());
  EXPECT_FALSE(amp.bus.chip_muted());
}

TEST(TAS58xxRawBiquads, FailedBiquadStopsTheCallAndTheRetryRewritesAll) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.amp.add_raw_biquad(1, 1, WORDS_B);
  amp.setup();
  amp.bus.eq_writes_left = 1;  // the left biquads are written, the right ones fail
  start_audio(amp);
  const int passes = amp.loop_until_idle();

  EXPECT_EQ(passes, 3);  // the EQ control, the left biquads, then the failure turned the loop off
  EXPECT_EQ(biquad_at(amp.bus, 0x24, 0x18), BYTES_A);
  EXPECT_EQ(amp.bus.eq_writes(), 1u);  // nothing tried after the failure
  EXPECT_TRUE(amp.amp.eq_pending());
  EXPECT_TRUE(amp.amp.status_has_warning());
  EXPECT_TRUE(amp.bus.chip_muted());

  amp.bus.eq_writes_left = -1;
  amp.bus.writes.clear();
  amp.amp.update();
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 2u);  // both channels again, including the one written before the failure
  EXPECT_FALSE(amp.amp.eq_pending());
  EXPECT_FALSE(amp.amp.status_has_warning());
}

TEST(TAS58xxRawBiquads, AudioRestartAfterAFailedBiquadRewritesAll) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  amp.bus.eq_writes_left = 1;  // the left biquad is written, the right one fails
  start_audio(amp);
  amp.loop_until_idle();
  EXPECT_TRUE(amp.amp.eq_pending());

  amp.bus.eq_writes_left = -1;
  amp.bus.writes.clear();
  start_audio(amp);  // the audio restarts before the update() retry
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 2u);  // both biquads written again
  EXPECT_FALSE(amp.amp.eq_pending());
  EXPECT_FALSE(amp.bus.chip_muted());
}

TEST(TAS58xxRawBiquads, WritesOneItemPerCallAtTheFastLoopRate) {
  Amp amp(&TAS5825M_MODEL);
  for (uint8_t bq = 0; bq < 4; bq++)
    amp.amp.add_raw_biquad(bq, NO_BQ, WORDS_A);
  amp.amp.add_raw_biquad(NO_BQ, 0, WORDS_B);
  amp.setup();
  start_audio(amp);
  EXPECT_TRUE(HighFrequencyLoopRequester::is_high_frequency());

  amp.loop();  // the EQ control
  EXPECT_EQ(amp.bus.eq_writes(), 0u);
  amp.loop();  // the left biquads, in one write up to the end of the page
  ASSERT_EQ(amp.bus.eq_writes(), 1u);
  EXPECT_EQ(amp.bus.writes.back().reg, 0x30);
  EXPECT_EQ(amp.bus.writes.back().bytes.size(), 80u);
  EXPECT_TRUE(amp.amp.eq_pending());
  EXPECT_FALSE(amp.amp.is_idle());
  EXPECT_TRUE(amp.bus.chip_muted());

  EXPECT_EQ(amp.loop_until_idle(), 1);  // the right biquad
  EXPECT_EQ(amp.bus.eq_writes(), 2u);
  EXPECT_FALSE(amp.amp.eq_pending());
  EXPECT_FALSE(amp.bus.chip_muted());
  EXPECT_FALSE(HighFrequencyLoopRequester::is_high_frequency());
}

// All 30 biquads, each with its own coefficients: five per call at most, and every one at its address
TEST(TAS58xxRawBiquads, WritesUpToFiveBiquadsPerCall) {
  for (const ModelInfo *model : {&TAS5805M_MODEL, &TAS5825M_MODEL}) {
    Amp amp(model);
    for (uint8_t bq = 0; bq < TAS58XX_BIQUADS_PER_CHANNEL; bq++) {
      amp.amp.add_raw_biquad(bq, NO_BQ, {bq, 0, 0, 0, 0x01020304});
      amp.amp.add_raw_biquad(NO_BQ, bq, {uint32_t{100} + bq, 0, 0, 0, 0x01020304});
    }
    amp.setup();
    start_audio(amp);
    amp.loop();  // the EQ control
    for (const size_t biquads : {5, 10, 15, 20, 25, 30}) {
      EXPECT_TRUE(amp.bus.chip_muted());
      amp.loop();
      size_t bytes = 0;
      for (const auto &write : amp.bus.writes)
        bytes += write.book == EQ_BOOK ? write.bytes.size() : 0;
      EXPECT_EQ(bytes, biquads * 20);
    }
    EXPECT_FALSE(amp.amp.eq_pending());
    EXPECT_FALSE(amp.bus.chip_muted());

    uint8_t page = model->biquad_page;
    uint8_t reg = model->biquad_register;
    for (uint8_t position = 0; position < 2 * TAS58XX_BIQUADS_PER_CHANNEL; position++) {
      std::array<uint8_t, 20> expected{};
      const bool right = position >= TAS58XX_BIQUADS_PER_CHANNEL;
      expected[3] = right ? 100 + position - TAS58XX_BIQUADS_PER_CHANNEL : position;
      for (uint8_t i = 0; i < 4; i++)
        expected[16 + i] = i + 1;
      EXPECT_EQ(biquad_at(amp.bus, page, reg), expected) << int(position);
      reg += 20;
      if (reg >= 0x80) {
        page++;
        reg -= 0x78;
      }
    }
  }
}

TEST(TAS58xxRawBiquads, FailedComponentRefusesMuteAndVolumeChanges) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  amp.amp.mark_failed();
  EXPECT_FALSE(amp.amp.set_mute_on());
  EXPECT_FALSE(amp.amp.is_muted());
  EXPECT_FALSE(amp.amp.set_volume(0.5f));
  EXPECT_NE(amp.amp.volume(), 0.5f);
}

TEST(TAS58xxRawBiquads, ForcedMuteKeepsTheChipMuted) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  EXPECT_TRUE(amp.bus.chip_muted());  // muted from the first DEVICE_CTRL_2 write
  EXPECT_FALSE(amp.amp.is_muted());

  EXPECT_TRUE(amp.amp.set_mute_off());  // stored, not refused
  EXPECT_TRUE(amp.bus.chip_muted());
  EXPECT_FALSE(amp.amp.is_muted());

  // activate() keeps the forced mute
  amp.amp.deactivate();
  amp.amp.activate();
  EXPECT_TRUE(amp.bus.chip_muted());

  start_audio(amp);
  amp.loop_until_idle();
  EXPECT_FALSE(amp.amp.eq_force_mute());
  EXPECT_FALSE(amp.bus.chip_muted());  // released with the user's state: unmuted
  EXPECT_EQ(amp.bus.at(0, 0, DEVICE_CTRL_2) & 0x03, PLAY);
}

TEST(TAS58xxRawBiquads, UserMuteKeptAfterTheHold) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  EXPECT_TRUE(amp.amp.set_mute_on());
  start_audio(amp);
  amp.loop_until_idle();
  EXPECT_FALSE(amp.amp.eq_force_mute());
  EXPECT_TRUE(amp.bus.chip_muted());
  EXPECT_TRUE(amp.amp.is_muted());
  // After the forced mute, mute changes reach the chip again
  EXPECT_TRUE(amp.amp.set_mute_off());
  EXPECT_FALSE(amp.bus.chip_muted());
}

TEST(TAS58xxRawBiquads, FailedReleaseKeepsTheHold) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  start_audio(amp);
  amp.bus.fail_device_ctrl_2 = true;
  amp.loop_until_idle();
  EXPECT_FALSE(amp.amp.eq_pending());
  EXPECT_TRUE(amp.amp.eq_force_mute());
  EXPECT_TRUE(amp.amp.status_has_warning());
  EXPECT_TRUE(amp.bus.chip_muted());

  amp.bus.fail_device_ctrl_2 = false;
  amp.amp.update();
  EXPECT_TRUE(HighFrequencyLoopRequester::is_high_frequency());
  amp.loop_until_idle();
  EXPECT_FALSE(amp.amp.eq_force_mute());
  EXPECT_FALSE(amp.amp.status_has_warning());
  EXPECT_FALSE(amp.bus.chip_muted());
}

TEST(TAS58xxRawBiquads, UpdateKeepsTheWarningWhileTheEqIsHeld) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  start_audio(amp);
  amp.bus.fail_device_ctrl_2 = true;
  amp.loop_until_idle();
  EXPECT_TRUE(amp.amp.status_has_warning());

  amp.amp.update();  // the status read works, but the output is still muted
  EXPECT_TRUE(amp.amp.status_has_warning());

  amp.bus.fail_device_ctrl_2 = false;
  amp.loop_until_idle();  // the retry started by update()
  EXPECT_FALSE(amp.amp.status_has_warning());
}

TEST(TAS58xxRawBiquads, DumpConfigWithRawBiquads) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.amp.set_raw_biquad_counts(1, 1, 2);
  amp.setup();
  amp.amp.dump_config();  // logs the biquad counts
  EXPECT_TRUE(amp.amp.eq_force_mute());
}

TEST(TAS58xxRawBiquads, NothingWrittenOutsidePlay) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  amp.bus.power_state = HIZ;
  start_audio(amp);
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 0u);
  EXPECT_TRUE(amp.amp.eq_pending());
  EXPECT_FALSE(amp.amp.status_has_warning());  // not a failure, just not yet

  // update() does not start the loop outside Play
  amp.amp.update();
  EXPECT_TRUE(amp.amp.is_idle());
  amp.bus.power_state = PLAY;
  amp.amp.update();
  amp.loop_until_idle();
  EXPECT_FALSE(amp.amp.eq_pending());
}

TEST(TAS58xxRawBiquads, LeavingPlayDuringTheRunWritesEverythingAgain) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  start_audio(amp);
  amp.loop();  // the EQ control
  amp.loop();
  amp.bus.power_state = HIZ;
  amp.loop();  // the last biquad; the power state is checked before the mute is released
  EXPECT_EQ(amp.bus.eq_writes(), 2u);
  EXPECT_TRUE(amp.amp.eq_pending());
  EXPECT_TRUE(amp.amp.eq_force_mute());
  EXPECT_TRUE(amp.bus.chip_muted());
  EXPECT_TRUE(amp.amp.is_idle());
  EXPECT_FALSE(amp.amp.status_has_warning());

  amp.bus.power_state = PLAY;
  amp.amp.update();
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 4u);
  EXPECT_FALSE(amp.amp.eq_pending());
  EXPECT_FALSE(amp.bus.chip_muted());
}

TEST(TAS58xxRawBiquads, VolumeChangeBetweenCallsGoesToTheControlBook) {
  Amp amp(&TAS5825M_MODEL);
  amp.amp.add_raw_biquad(0, NO_BQ, WORDS_A);
  amp.setup();
  start_audio(amp);
  amp.loop();
  EXPECT_EQ(amp.bus.book, 0);  // the control port is selected between calls
  amp.bus.writes.clear();
  EXPECT_TRUE(amp.amp.set_volume(0.5f));
  ASSERT_EQ(amp.bus.writes.size(), 1u);
  EXPECT_EQ(amp.bus.writes[0].book, 0);
  EXPECT_EQ(amp.bus.writes[0].page, 0);

  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 1u);
  EXPECT_FALSE(amp.amp.eq_pending());
}

TEST(TAS58xxRawBiquads, DeactivateAndActivateBetweenCallsGoToTheControlBook) {
  Amp amp(&TAS5825M_MODEL);
  amp.amp.add_raw_biquad(0, NO_BQ, WORDS_A);
  amp.setup();
  start_audio(amp);
  amp.loop();
  EXPECT_EQ(amp.bus.book, 0);  // the control port is selected between calls
  amp.bus.writes.clear();
  amp.amp.deactivate();
  amp.amp.activate();
  ASSERT_FALSE(amp.bus.writes.empty());
  for (const auto &write : amp.bus.writes) {
    EXPECT_EQ(write.book, 0) << int(write.reg);
    EXPECT_EQ(write.page, 0) << int(write.reg);
  }
  EXPECT_TRUE(amp.bus.chip_muted());  // still forced until the EQ is written

  amp.bus.writes.clear();
  amp.loop_until_idle();
  ASSERT_FALSE(amp.bus.writes.empty());
  EXPECT_EQ(amp.bus.writes[0].book, 0x8C);  // the DSP may have slept: the EQ control again
  EXPECT_EQ(amp.bus.eq_writes(), 1u);
  EXPECT_FALSE(amp.amp.eq_force_mute());
}

TEST(TAS58xxRawBiquads, AudioRestartDuringTheRunWritesEverythingAgain) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  start_audio(amp);
  amp.loop();  // the EQ control
  amp.loop();
  EXPECT_EQ(amp.bus.eq_writes(), 1u);

  start_audio(amp);  // clocks stopped and started again: the DSP may have lost the writes
  amp.bus.writes.clear();
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 2u);
  bool eq_control_written = false;
  for (const auto &write : amp.bus.writes)
    eq_control_written |= write.book == 0 && write.page == 0 && write.reg == 0x66;
  EXPECT_TRUE(eq_control_written);
  EXPECT_FALSE(amp.amp.eq_pending());
  EXPECT_FALSE(amp.bus.chip_muted());
}

TEST(TAS58xxRawBiquads, AudioStartAfterTheEqIsWrittenWritesNothingAgain) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  start_audio(amp);
  amp.loop_until_idle();
  amp.bus.writes.clear();
  start_audio(amp);
  amp.loop_until_idle();
  EXPECT_TRUE(amp.bus.writes.empty());
  EXPECT_FALSE(amp.bus.chip_muted());
}

TEST(TAS58xxRawBiquads, MixerFailureWarnsUntilTheEqIsWritten) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  amp.bus.fail_mixer = true;
  start_audio(amp);
  EXPECT_TRUE(amp.amp.status_has_warning());
  EXPECT_TRUE(amp.amp.is_idle());
  EXPECT_EQ(amp.bus.eq_writes(), 0u);
  EXPECT_TRUE(amp.bus.chip_muted());

  amp.bus.fail_mixer = false;
  amp.amp.update();  // the status read works and the mixer is written; the EQ is still to write
  EXPECT_TRUE(amp.amp.status_has_warning());
  amp.loop_until_idle();
  EXPECT_FALSE(amp.amp.eq_pending());
  EXPECT_FALSE(amp.amp.status_has_warning());
  EXPECT_FALSE(amp.bus.chip_muted());
}

TEST(TAS58xxRawBiquads, MixerFailureWithoutRawBiquadsOnlyLogs) {
  Amp amp(&TAS5805M_MODEL);
  amp.setup();
  amp.bus.fail_mixer = true;
  start_audio(amp);
  EXPECT_FALSE(amp.amp.status_has_warning());
  EXPECT_TRUE(amp.amp.is_idle());
}

TEST(TAS58xxRawBiquads, UpdateBetweenCallsDoesNotDisturbTheRun) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  start_audio(amp);
  amp.loop();
  amp.loop();
  amp.amp.update();  // reads the faults and the power state on book 0
  EXPECT_FALSE(amp.amp.is_idle());
  EXPECT_TRUE(amp.amp.eq_force_mute());

  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 2u);  // each biquad once
  EXPECT_FALSE(amp.amp.eq_pending());
  EXPECT_FALSE(amp.amp.status_has_warning());
  EXPECT_FALSE(amp.bus.chip_muted());
}

// I2C acknowledged every write, but the DSP reports that the left biquad write failed: the run stops there, the
// output stays muted, update() clears the fault and writes everything again
TEST(TAS58xxRawBiquads, BiquadWriteErrorKeepsTheHoldAndWritesEverythingAgain) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  amp.bus.bq_wr_errors = 1;
  start_audio(amp);
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 1u);
  EXPECT_TRUE(amp.amp.eq_pending());
  EXPECT_TRUE(amp.amp.status_has_warning());
  EXPECT_TRUE(amp.bus.chip_muted());

  amp.bus.writes.clear();
  amp.amp.update();
  EXPECT_EQ(amp.bus.at(0, 0, GLOBAL_FAULT1), 0);  // cleared before the retry
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 2u);
  EXPECT_FALSE(amp.amp.eq_pending());
  EXPECT_FALSE(amp.amp.status_has_warning());
  EXPECT_FALSE(amp.bus.chip_muted());
}

TEST(TAS58xxRawBiquads, FailedFaultReadKeepsTheHoldAndWritesEverythingAgain) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  start_audio(amp);
  amp.bus.reads_left = 1;  // the power state read works, the fault read after the left biquad fails
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 1u);  // the run stopped there
  EXPECT_TRUE(amp.amp.eq_pending());
  EXPECT_TRUE(amp.amp.status_has_warning());
  EXPECT_TRUE(amp.bus.chip_muted());

  amp.bus.reads_left = -1;
  amp.bus.writes.clear();
  amp.amp.update();
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 2u);
  EXPECT_FALSE(amp.amp.status_has_warning());
  EXPECT_FALSE(amp.bus.chip_muted());
}

TEST(TAS58xxRawBiquads, DacWithoutRawBiquadsWritesNoEq) {
  Amp amp(&TAS5825M_MODEL);
  amp.setup();
  EXPECT_FALSE(amp.bus.chip_muted());
  EXPECT_FALSE(amp.amp.eq_force_mute());
  start_audio(amp);
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 0u);
  for (const auto &write : amp.bus.writes)
    EXPECT_FALSE(write.book == 0x8C && write.page == 0x0B && write.reg == 0x28);
  EXPECT_TRUE(amp.amp.is_idle());
}

TEST(TAS58xxRawBiquads, MixerWriteUnchanged) {
  Amp amp(&TAS5805M_MODEL);
  amp.setup();
  start_audio(amp);
  ASSERT_EQ(amp.bus.writes.size(), 1u);
  EXPECT_EQ(amp.bus.writes[0].book, 0x8C);
  EXPECT_EQ(amp.bus.writes[0].page, 0x29);
  EXPECT_EQ(amp.bus.writes[0].reg, 0x18);
  EXPECT_EQ(amp.bus.writes[0].bytes, (std::vector<uint8_t>{0, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x80, 0, 0}));
  EXPECT_EQ(amp.bus.book, 0);
  EXPECT_EQ(amp.bus.page, 0);
}

TEST(TAS58xxRawBiquads, FailedPageSelectStopsAndReturnsToControlPort) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(5, NO_BQ, WORDS_A);  // BQ6 left continues on the next page
  amp.setup();
  amp.bus.fail_eq_page_select = 0x25;  // the change from page 0x24 to 0x25 inside the write
  start_audio(amp);
  amp.loop_until_idle();
  EXPECT_TRUE(amp.amp.eq_pending());
  EXPECT_TRUE(amp.amp.status_has_warning());
  EXPECT_EQ(amp.bus.book, 0);  // the page cache was dropped, so the full book and page select ran
  EXPECT_EQ(amp.bus.page, 0);

  amp.amp.update();
  amp.loop_until_idle();
  EXPECT_FALSE(amp.amp.eq_pending());
  EXPECT_EQ(biquad_at(amp.bus, 0x24, 0x7C), BYTES_A);
}

// The first write stops inside a biquad; the retry still stores every biquad at its address
TEST(TAS58xxRawBiquads, RetryAfterAnIncompleteBiquadStoresEveryBiquad) {
  for (const ModelInfo *model : {&TAS5805M_MODEL, &TAS5825M_MODEL}) {
    Amp amp(model);
    for (uint8_t bq = 0; bq < TAS58XX_BIQUADS_PER_CHANNEL; bq++)
      amp.amp.add_raw_biquad(bq, bq, WORDS_A);
    amp.setup();
    amp.bus.fail_eq_page_select = model->biquad_page + 1;
    start_audio(amp);
    amp.loop_until_idle();
    EXPECT_TRUE(amp.amp.status_has_warning());
    EXPECT_TRUE(amp.bus.chip_muted());

    amp.amp.update();
    amp.loop_until_idle();
    EXPECT_FALSE(amp.bus.chip_muted());
    uint8_t page = model->biquad_page;
    uint8_t reg = model->biquad_register;
    for (uint8_t position = 0; position < 2 * TAS58XX_BIQUADS_PER_CHANNEL; position++) {
      EXPECT_EQ(biquad_at(amp.bus, page, reg), BYTES_A) << int(position);
      reg += 20;
      if (reg >= 0x80) {
        page++;
        reg -= 0x78;
      }
    }
  }
}

TEST(TAS58xxRawBiquads, FailedFirstCoefficientWriteKeepsTheHold) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  amp.bus.fail_first_coef = true;
  start_audio(amp);
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 0u);
  EXPECT_TRUE(amp.amp.status_has_warning());
  EXPECT_TRUE(amp.bus.chip_muted());

  amp.bus.fail_first_coef = false;
  amp.amp.update();
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 2u);
  EXPECT_FALSE(amp.amp.status_has_warning());
  EXPECT_FALSE(amp.bus.chip_muted());
}

TEST(TAS58xxRawBiquads, PowerStateReadFailureWritesNothing) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  start_audio(amp);
  amp.bus.fail_reads = true;
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 0u);
  EXPECT_TRUE(amp.amp.eq_pending());
  EXPECT_TRUE(amp.amp.is_idle());
  EXPECT_TRUE(amp.amp.status_has_warning());
  EXPECT_TRUE(amp.bus.chip_muted());

  amp.bus.fail_reads = false;
  amp.amp.update();
  EXPECT_TRUE(amp.amp.status_has_warning());  // kept until the EQ is written
  amp.loop_until_idle();
  EXPECT_FALSE(amp.amp.eq_pending());
  EXPECT_FALSE(amp.amp.status_has_warning());
}

TEST(TAS58xxRawBiquads, FailedBookSelectStopsAndReturnsToControlPort) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, NO_BQ, WORDS_A);
  amp.setup();
  amp.bus.fail_eq_book_select = true;
  start_audio(amp);
  amp.loop_until_idle();
  EXPECT_TRUE(amp.amp.eq_pending());
  EXPECT_TRUE(amp.amp.status_has_warning());
  EXPECT_EQ(amp.bus.book, 0);
  EXPECT_EQ(amp.bus.page, 0);

  amp.amp.update();
  amp.loop_until_idle();
  EXPECT_FALSE(amp.amp.eq_pending());
  EXPECT_EQ(biquad_at(amp.bus, 0x24, 0x18), BYTES_A);
}

TEST(TAS58xxRawBiquads, FailedFinalPowerStateReadKeepsTheHoldAndWritesEverythingAgain) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  start_audio(amp);
  amp.bus.reads_left = 3;  // the power state read and both fault reads work, the last power state read fails
  amp.loop_until_idle();
  EXPECT_TRUE(amp.amp.eq_pending());
  EXPECT_TRUE(amp.amp.eq_force_mute());
  EXPECT_TRUE(amp.amp.status_has_warning());
  EXPECT_TRUE(amp.bus.chip_muted());
  EXPECT_TRUE(amp.amp.is_idle());

  amp.bus.reads_left = -1;
  amp.bus.writes.clear();
  amp.amp.update();
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 2u);
  EXPECT_FALSE(amp.amp.eq_force_mute());
  EXPECT_FALSE(amp.amp.status_has_warning());
  EXPECT_FALSE(amp.bus.chip_muted());
}

TEST(TAS58xxRawBiquads, UserMuteChangesDuringTheHoldAreStoredNotWritten) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  EXPECT_TRUE(amp.amp.set_mute_on());
  EXPECT_TRUE(amp.amp.is_muted());
  EXPECT_TRUE(amp.amp.set_mute_off());  // the unmute waits for the release
  EXPECT_FALSE(amp.amp.is_muted());
  EXPECT_TRUE(amp.bus.chip_muted());
}

TEST(TAS58xxRawBiquads, FailedReturnToControlPortFailsTheStatusReadAndRecovers) {
  Amp amp(&TAS5825M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  start_audio(amp);
  amp.bus.fail_control_selects = 3;
  amp.loop();  // neither the EQ write nor its cleanup returns to the control port
  amp.amp.update();
  EXPECT_TRUE(amp.amp.status_has_warning());

  amp.amp.update();
  amp.loop_until_idle();
  EXPECT_FALSE(amp.amp.status_has_warning());
  EXPECT_FALSE(amp.amp.eq_force_mute());
}

TEST(TAS58xxRawBiquads, FailedReturnToControlPortRefusesTheVolumeChange) {
  Amp amp(&TAS5825M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  start_audio(amp);
  amp.bus.fail_control_selects = 3;
  amp.loop();  // neither the EQ write nor its cleanup returns to the control port
  EXPECT_FALSE(amp.amp.set_volume(0.5f));
  EXPECT_NE(amp.amp.volume(), 0.5f);
  EXPECT_TRUE(amp.amp.set_volume(0.5f));
}

TEST(TAS58xxRawBiquads, StatusReadFailureAfterAFailedEqWriteKeepsTheWarning) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  start_audio(amp);
  amp.bus.fail_device_ctrl_2 = true;
  amp.loop_until_idle();
  EXPECT_TRUE(amp.amp.status_has_warning());

  amp.bus.fail_reads = true;
  amp.amp.update();
  EXPECT_TRUE(amp.amp.status_has_warning());
  EXPECT_TRUE(amp.amp.is_idle());  // the failed read stops update() before it restarts the loop
}

TEST(TAS58xxRawBiquads, StatusReadFailureBeforeAudioClearsOnTheNextRead) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  amp.setup();
  amp.bus.fail_reads = true;
  amp.amp.update();
  EXPECT_TRUE(amp.amp.status_has_warning());

  amp.bus.fail_reads = false;
  amp.amp.update();  // the mute is forced but no EQ write failed
  EXPECT_FALSE(amp.amp.status_has_warning());
  amp.loop_until_idle();
}

// The activate switch is only published in these tests, never written
static void activate_not_written(switch_::Switch * /*entity*/, bool /*state*/) {}

// An on_turn_on automation of the activate switch runs inside setup(); the EQ write it starts keeps its loop
TEST(TAS58xxRawBiquads, MixerChangeWhenTheActivateSwitchTurnsOnAtBootWritesTheEq) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, WORDS_A);
  switch_::ApplySwitch<activate_not_written> activate;
  amp.amp.set_activate_switch(&activate);
  activate.add_on_state_callback([&amp](bool state) {
    if (state)
      amp.amp.apply_mixer_mode(MIXER_MODE_MONO);
  });
  amp.setup();
  // Without update() or an audio start
  amp.loop_until_idle();
  EXPECT_EQ(biquad_at(amp.bus, 0x24, 0x18), BYTES_A);
  EXPECT_EQ(biquad_at(amp.bus, 0x26, 0x54), BYTES_A);
  EXPECT_FALSE(amp.amp.eq_force_mute());
  EXPECT_FALSE(amp.bus.chip_muted());
}

}  // namespace esphome::tas58xx::testing
