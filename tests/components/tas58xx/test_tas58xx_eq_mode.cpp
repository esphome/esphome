#include <algorithm>
#include <array>
#include <vector>

#include "common.h"

namespace esphome::tas58xx::testing {

static constexpr std::array<uint32_t, 5> CUT{0x07FB2FA0, 0xF00E1A3C, 0x07F6BBBD, 0x0FF1E5C4, 0xF80E14A4};
static constexpr std::array<uint32_t, 5> PEAK{0x0810A1B2, 0xF0359B10, 0x07C4E0FE, 0x0FCA64F0, 0xF82A7D50};
static constexpr std::array<uint8_t, 20> CUT_BYTES{0x07, 0xFB, 0x2F, 0xA0, 0xF0, 0x0E, 0x1A, 0x3C, 0x07, 0xF6,
                                                   0xBB, 0xBD, 0x0F, 0xF1, 0xE5, 0xC4, 0xF8, 0x0E, 0x14, 0xA4};
static constexpr std::array<uint8_t, 20> PEAK_BYTES{0x08, 0x10, 0xA1, 0xB2, 0xF0, 0x35, 0x9B, 0x10, 0x07, 0xC4,
                                                    0xE0, 0xFE, 0x0F, 0xCA, 0x64, 0xF0, 0xF8, 0x2A, 0x7D, 0x50};
static constexpr std::array<uint8_t, 20> FLAT_BYTES{0x08, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
static constexpr uint8_t FS_MON = 0x37;

// BQn left on TAS5805M: page 0x24 register 0x18 + 20 bytes per biquad; BQ1 and BQ2 stay on page 0x24
static std::array<uint8_t, 20> left_biquad(DspBus &bus, uint8_t bq) {
  std::array<uint8_t, 20> bytes{};
  for (uint8_t i = 0; i < 20; i++)
    bytes[i] = bus.at(EQ_BOOK, 0x24, 0x18 + bq * 20 + i);
  return bytes;
}

// A TAS5805M with a cut that the switch turns off (BQ1 left) and a peak that stays on (BQ2 left), written
static void setup_case_b(Amp &amp) {
  amp.amp.add_raw_biquad(0, NO_BQ, CUT, false);
  amp.amp.add_raw_biquad(1, NO_BQ, PEAK);
  amp.amp.set_raw_biquad_counts(2, 0, 1);
  amp.setup();
  amp.amp.on_audio_started();
  amp.loop_until_idle();
  amp.bus.writes.clear();
}

TEST(TAS58xxEqMode, CaseBOffWritesOnlyTheSwitchableBiquadsFlat) {
  Amp amp(&TAS5805M_MODEL);
  setup_case_b(amp);

  EXPECT_TRUE(amp.amp.set_eq_mode(false));
  EXPECT_TRUE(amp.amp.eq_force_mute());
  EXPECT_TRUE(amp.bus.chip_muted());
  amp.loop_until_idle();

  EXPECT_EQ(left_biquad(amp.bus, 0), FLAT_BYTES);
  EXPECT_EQ(left_biquad(amp.bus, 1), PEAK_BYTES);
  EXPECT_EQ(amp.bus.eq_writes(), 1u);  // the peak was not rewritten
  EXPECT_EQ(amp.bus.at(0, 0, 0x66), 0x08);
  EXPECT_FALSE(amp.amp.eq_force_mute());
  EXPECT_FALSE(amp.bus.chip_muted());

  amp.bus.writes.clear();
  EXPECT_TRUE(amp.amp.set_eq_mode(true));
  amp.loop_until_idle();
  EXPECT_EQ(left_biquad(amp.bus, 0), CUT_BYTES);
  EXPECT_EQ(amp.bus.eq_writes(), 1u);
  EXPECT_FALSE(amp.bus.chip_muted());
}

// An on_boot above the setup priority can turn EQ off before setup(); setup() ends the fast loop, also when it fails
TEST(TAS58xxEqMode, EqOffBeforeSetupEndsTheFastLoop) {
  for (const bool setup_fails : {false, true}) {
    Amp amp(&TAS5805M_MODEL);
    amp.amp.add_raw_biquad(0, 0, CUT, false);
    amp.amp.set_raw_biquad_counts(1, 1, 0);
    EXPECT_TRUE(amp.amp.set_eq_mode(false));
    EXPECT_TRUE(HighFrequencyLoopRequester::is_high_frequency());
    amp.bus.fail_device_ctrl_2 = setup_fails;
    amp.setup();
    EXPECT_EQ(amp.amp.is_failed(), setup_fails);
    EXPECT_FALSE(HighFrequencyLoopRequester::is_high_frequency());
    if (!setup_fails) {
      amp.amp.on_audio_started();
      amp.loop_until_idle();
      EXPECT_EQ(amp.bus.at(0, 0, 0x66), 0x09);  // EQ off from before setup() is written
    }
  }
}

TEST(TAS58xxEqMode, CaseATas5805mBypassesTheEq) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, 0, CUT, false);
  amp.amp.set_raw_biquad_counts(1, 1, 0);
  amp.setup();
  amp.amp.on_audio_started();
  amp.loop_until_idle();
  amp.bus.writes.clear();

  EXPECT_TRUE(amp.amp.set_eq_mode(false));
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.at(0, 0, 0x66), 0x09);
  EXPECT_EQ(amp.bus.eq_writes(), 0u);  // biquads untouched
  EXPECT_EQ(left_biquad(amp.bus, 0), CUT_BYTES);
  EXPECT_FALSE(amp.bus.chip_muted());

  EXPECT_TRUE(amp.amp.set_eq_mode(true));
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.at(0, 0, 0x66), 0x08);
  EXPECT_EQ(amp.bus.eq_writes(), 0u);
}

TEST(TAS58xxEqMode, CaseATas5825mSetsBypassEqOnly) {
  Amp amp(&TAS5825M_MODEL);
  amp.amp.add_raw_biquad(0, 0, CUT, false);
  amp.amp.set_raw_biquad_counts(1, 1, 0);
  amp.setup();
  amp.amp.on_audio_started();
  amp.loop_until_idle();

  EXPECT_TRUE(amp.amp.set_eq_mode(false));
  amp.loop_until_idle();
  // Gang EQ (0x28) stays 0, Bypass EQ (0x2C) is 1, big endian
  for (uint8_t reg = 0x28; reg < 0x2F; reg++)
    EXPECT_EQ(amp.bus.at(0x8C, 0x0B, reg), 0) << int(reg);
  EXPECT_EQ(amp.bus.at(0x8C, 0x0B, 0x2F), 1);

  EXPECT_TRUE(amp.amp.set_eq_mode(true));
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.at(0x8C, 0x0B, 0x2F), 0);
}

TEST(TAS58xxEqMode, QuickChangesWriteOnlyTheLastState) {
  Amp amp(&TAS5805M_MODEL);
  setup_case_b(amp);

  EXPECT_TRUE(amp.amp.set_eq_mode(false));
  EXPECT_TRUE(amp.amp.set_eq_mode(true));
  EXPECT_TRUE(amp.amp.set_eq_mode(false));
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 1u);
  EXPECT_EQ(left_biquad(amp.bus, 0), FLAT_BYTES);
  EXPECT_FALSE(amp.amp.eq_force_mute());
  EXPECT_FALSE(amp.bus.chip_muted());
}

// With every biquad always on (while_eq_on empty) the switch changes no filter, so nothing is written or muted
TEST(TAS58xxEqMode, AllAlwaysOnSwitchesWithoutMute) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, NO_BQ, PEAK);
  amp.amp.set_raw_biquad_counts(1, 0, 1);
  amp.setup();
  amp.amp.on_audio_started();
  amp.loop_until_idle();
  amp.bus.writes.clear();
  for (const bool on : {false, true}) {
    EXPECT_TRUE(amp.amp.set_eq_mode(on));
    EXPECT_TRUE(amp.bus.writes.empty());
    EXPECT_FALSE(amp.amp.eq_force_mute());
    EXPECT_FALSE(amp.bus.chip_muted());
    EXPECT_TRUE(amp.amp.is_idle());
  }
  EXPECT_EQ(left_biquad(amp.bus, 0), PEAK_BYTES);
}

TEST(TAS58xxEqMode, SameStateWritesNothing) {
  Amp amp(&TAS5805M_MODEL);
  setup_case_b(amp);
  EXPECT_TRUE(amp.amp.set_eq_mode(true));
  EXPECT_TRUE(amp.bus.writes.empty());
  EXPECT_FALSE(amp.amp.eq_force_mute());
  EXPECT_TRUE(amp.amp.is_idle());
}

TEST(TAS58xxEqMode, FailedMuteWriteChangesNothing) {
  Amp amp(&TAS5805M_MODEL);
  setup_case_b(amp);
  amp.bus.fail_device_ctrl_2 = true;
  EXPECT_FALSE(amp.amp.set_eq_mode(false));
  EXPECT_FALSE(amp.amp.eq_force_mute());
  EXPECT_FALSE(amp.amp.eq_pending());

  // Still on: the next change goes from on
  amp.bus.fail_device_ctrl_2 = false;
  EXPECT_TRUE(amp.amp.set_eq_mode(false));
  amp.loop_until_idle();
  EXPECT_EQ(left_biquad(amp.bus, 0), FLAT_BYTES);
}

TEST(TAS58xxEqMode, OffBeforeAudioIsWrittenWhenPlayBegins) {
  Amp amp(&TAS5805M_MODEL);
  amp.amp.add_raw_biquad(0, NO_BQ, CUT, false);
  amp.amp.add_raw_biquad(1, NO_BQ, PEAK);
  amp.amp.set_raw_biquad_counts(2, 0, 1);
  amp.setup();
  EXPECT_TRUE(amp.amp.set_eq_mode(false));
  amp.loop_until_idle();  // the mixer is not written yet: nothing happens
  EXPECT_EQ(amp.bus.eq_writes(), 0u);
  EXPECT_TRUE(amp.bus.chip_muted());

  amp.amp.on_audio_started();
  amp.loop_until_idle();
  EXPECT_EQ(left_biquad(amp.bus, 0), FLAT_BYTES);  // the cut was never written
  EXPECT_EQ(left_biquad(amp.bus, 1), PEAK_BYTES);
  EXPECT_FALSE(amp.bus.chip_muted());
}

TEST(TAS58xxEqMode, ResetWhileOffWritesTheOffState) {
  Amp amp(&TAS5805M_MODEL);
  setup_case_b(amp);
  EXPECT_TRUE(amp.amp.set_eq_mode(false));
  amp.loop_until_idle();

  // A reset clears the DSP memory; the full write follows the switch
  amp.bus.memory.clear();
  EXPECT_TRUE(amp.amp.init());
  EXPECT_TRUE(amp.bus.chip_muted());
  amp.amp.on_audio_started();
  amp.loop_until_idle();
  EXPECT_EQ(left_biquad(amp.bus, 0), FLAT_BYTES);
  EXPECT_EQ(left_biquad(amp.bus, 1), PEAK_BYTES);
  EXPECT_FALSE(amp.bus.chip_muted());
}

TEST(TAS58xxEqMode, MuteRampFromInputRate) {
  struct Case {
    uint8_t fs_mon;
    uint8_t ramp_ms;
  };
  static constexpr Case CASES[] = {
      {0x09, 10},        // 48 kHz (also 44.1 kHz)
      {0x30 | 0x0B, 5},  // 96 kHz (also 88.2 kHz); the upper bits are the SCLK ratio
      {0x0D, 5},         // 192 kHz (also 176.4 kHz)
      {0x04, 34},        // 16 kHz
      {0x00, 34},        // FS error
  };
  Amp amp(&TAS5805M_MODEL);
  setup_case_b(amp);
  for (const Case &c : CASES) {
    amp.bus.memory[{0, 0, FS_MON}] = c.fs_mon;
    EXPECT_EQ(amp.amp.mute_ramp_ms(), c.ramp_ms) << int(c.fs_mon);
  }

  amp.bus.fail_reads = true;
  EXPECT_EQ(amp.amp.mute_ramp_ms(), 34);
  amp.bus.fail_reads = false;
}

TEST(TAS58xxEqMode, FailedComponentRefusesTheChange) {
  Amp amp(&TAS5805M_MODEL);
  setup_case_b(amp);
  EXPECT_TRUE(amp.amp.set_eq_mode(false));
  amp.loop_until_idle();

  // A failed component refuses the change and writes nothing
  amp.amp.mark_failed();
  amp.bus.writes.clear();
  EXPECT_FALSE(amp.amp.set_eq_mode(true));
  EXPECT_TRUE(amp.bus.writes.empty());
  EXPECT_FALSE(amp.amp.eq_force_mute());
}

TEST(TAS58xxEqMode, WritesWaitForTheMuteRamp) {
  Amp amp(&TAS5805M_MODEL);
  setup_case_b(amp);
  amp.bus.memory[{0, 0, FS_MON}] = 0x00;  // FS error: 34 ms
  EXPECT_TRUE(amp.amp.set_eq_mode(false));

  amp.clock_ahead_ms = static_cast<uint32_t>(-5);  // loop clock 5 ms before the switch call
  amp.loop();
  amp.clock_ahead_ms = 0;
  amp.loop();
  EXPECT_EQ(amp.bus.eq_writes(), 0u);
  EXPECT_FALSE(amp.amp.is_idle());  // waiting, not stopped

  amp.clock_ahead_ms = 40;
  amp.loop_until_idle();
  EXPECT_EQ(amp.bus.eq_writes(), 1u);
  EXPECT_FALSE(amp.bus.chip_muted());
}

// Past 2^31 ms (24.8 days) of uptime, at boot and long after a switch, the full write is not held by a mute ramp wait
TEST(TAS58xxEqMode, LongUptimeDoesNotHoldTheWrites) {
  Amp boot(&TAS5805M_MODEL);
  boot.clock_ahead_ms = 0x80000000u;
  setup_case_b(boot);
  EXPECT_FALSE(boot.bus.chip_muted());

  Amp amp(&TAS5805M_MODEL);
  setup_case_b(amp);
  EXPECT_TRUE(amp.amp.set_eq_mode(false));
  amp.clock_ahead_ms = 40;
  amp.loop_until_idle();
  amp.clock_ahead_ms = 0x80000000u;
  amp.bus.memory.clear();
  EXPECT_TRUE(amp.amp.init());
  amp.amp.on_audio_started();
  amp.loop_until_idle();
  EXPECT_EQ(left_biquad(amp.bus, 0), FLAT_BYTES);
  EXPECT_FALSE(amp.bus.chip_muted());

  // A switch before the first audio start, and audio 24.8 days later
  Amp quiet(&TAS5805M_MODEL);
  quiet.amp.add_raw_biquad(0, NO_BQ, CUT, false);
  quiet.amp.add_raw_biquad(1, NO_BQ, PEAK);
  quiet.amp.set_raw_biquad_counts(2, 0, 1);
  quiet.setup();
  EXPECT_TRUE(quiet.amp.set_eq_mode(false));
  quiet.loop_until_idle();                    // the mixer is not written yet: the loop stops
  quiet.clock_ahead_ms = 0x80000000u + 1000;  // past 2^31 ms after the end of the wait
  quiet.amp.on_audio_started();
  quiet.loop_until_idle();
  EXPECT_EQ(left_biquad(quiet.bus, 0), FLAT_BYTES);
  EXPECT_FALSE(quiet.bus.chip_muted());
}

TEST(TAS58xxEqMode, UserMuteKeptAfterASwitch) {
  Amp amp(&TAS5805M_MODEL);
  setup_case_b(amp);
  EXPECT_TRUE(amp.amp.set_mute_on());
  EXPECT_TRUE(amp.amp.set_eq_mode(false));
  EXPECT_TRUE(amp.amp.set_mute_off());  // applied once the EQ is written
  EXPECT_TRUE(amp.bus.chip_muted());
  EXPECT_TRUE(amp.amp.set_mute_on());
  amp.loop_until_idle();
  EXPECT_TRUE(amp.bus.chip_muted());
  EXPECT_TRUE(amp.amp.is_muted());
}

// Every switch writes the EQ control and sets the first coefficient before the biquads, also for a partial write
TEST(TAS58xxEqMode, SwitchStartsAtAFirstCoefficient) {
  Amp amp(&TAS5805M_MODEL);
  setup_case_b(amp);
  // The DSP is left inside a biquad
  const uint8_t stray[4]{1, 2, 3, 4};
  ASSERT_TRUE(amp.amp.write_dsp_bytes(EQ_BOOK, 0x24, 0x18, stray, sizeof(stray)));
  for (const bool on : {false, true}) {
    EXPECT_TRUE(amp.amp.set_eq_mode(on));
    amp.loop_until_idle();
    EXPECT_EQ(left_biquad(amp.bus, 0), on ? CUT_BYTES : FLAT_BYTES);
    EXPECT_EQ(left_biquad(amp.bus, 1), PEAK_BYTES);
    EXPECT_FALSE(amp.bus.chip_muted());
  }
}

// 15 biquads on the left, some always on: a switch writes the others in blocks of up to five that follow each other
TEST(TAS58xxEqMode, SwitchWritesOnlyTheRunsOfSwitchableBiquads) {
  struct Case {
    std::vector<uint8_t> always_on;  // BQ numbers, 0-14
    std::vector<size_t> blocks;      // Biquads in each write
  };
  const Case cases[] = {
      {{0}, {5, 5, 4}},
      {{14}, {5, 5, 4}},
      {{0, 1, 2, 3, 4, 5, 6, 7, 8}, {5, 1}},
      {{2, 5, 13}, {2, 2, 5, 2, 1}},
      {{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 14}, {1}},
  };
  for (const ModelInfo *model : {&TAS5805M_MODEL, &TAS5825M_MODEL}) {
    for (const Case &c : cases) {
      Amp amp(model);
      auto is_always_on = [&c](uint8_t bq) {
        return std::find(c.always_on.begin(), c.always_on.end(), bq) != c.always_on.end();
      };
      for (uint8_t bq = 0; bq < TAS58XX_BIQUADS_PER_CHANNEL; bq++)
        amp.amp.add_raw_biquad(bq, NO_BQ, {uint32_t{1} + bq, 0, 0, 0, 0}, is_always_on(bq));
      amp.amp.set_raw_biquad_counts(TAS58XX_BIQUADS_PER_CHANNEL, 0, c.always_on.size());
      amp.setup();
      amp.amp.on_audio_started();
      amp.loop_until_idle();

      for (const bool on : {false, true}) {
        EXPECT_TRUE(amp.amp.set_eq_mode(on));
        amp.clock_ahead_ms = 40;
        amp.loop();  // the EQ control
        for (const size_t biquads : c.blocks) {
          EXPECT_TRUE(amp.bus.chip_muted());
          amp.bus.writes.clear();
          amp.loop();
          size_t bytes = 0;
          for (const auto &write : amp.bus.writes)
            bytes += write.book == EQ_BOOK ? write.bytes.size() : 0;
          EXPECT_EQ(bytes, biquads * BIQUAD_BYTES);
        }
        EXPECT_FALSE(amp.amp.eq_pending());
        EXPECT_FALSE(amp.bus.chip_muted());
        amp.clock_ahead_ms = 0;

        uint8_t page = model->biquad_page;
        uint8_t reg = model->biquad_register;
        for (uint8_t bq = 0; bq < TAS58XX_BIQUADS_PER_CHANNEL; bq++) {
          std::array<uint8_t, 20> expected{};
          if (on || is_always_on(bq)) {
            expected[3] = bq + 1;
          } else {
            expected = FLAT_BYTES;
          }
          EXPECT_EQ(biquad_at(amp.bus, page, reg), expected) << int(bq);
          reg += BIQUAD_BYTES;
          if (reg >= 0x80) {
            page++;
            reg -= 0x78;
          }
        }
      }
    }
  }
}

// A write that fails during a switch keeps the output muted; update() writes every biquad again in the new mode
TEST(TAS58xxEqMode, FailedWriteDuringASwitchWritesEverythingAgain) {
  for (const bool dsp_error : {false, true}) {
    Amp amp(&TAS5805M_MODEL);
    setup_case_b(amp);
    if (dsp_error) {
      amp.bus.bq_wr_errors = 1;
    } else {
      amp.bus.eq_writes_left = 0;
    }
    EXPECT_TRUE(amp.amp.set_eq_mode(false));
    amp.loop_until_idle();
    EXPECT_TRUE(amp.amp.status_has_warning());
    EXPECT_TRUE(amp.bus.chip_muted());

    amp.bus.eq_writes_left = -1;
    amp.bus.memory[{EQ_BOOK, 0x24, 0x18 + 20}] = 0;  // the peak is written again too
    amp.amp.update();
    amp.loop_until_idle();
    EXPECT_EQ(left_biquad(amp.bus, 0), FLAT_BYTES);
    EXPECT_EQ(left_biquad(amp.bus, 1), PEAK_BYTES);
    EXPECT_FALSE(amp.amp.status_has_warning());
    EXPECT_FALSE(amp.bus.chip_muted());
  }
}

}  // namespace esphome::tas58xx::testing
