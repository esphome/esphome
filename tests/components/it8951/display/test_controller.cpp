#include <gtest/gtest.h>

#include <algorithm>

#include "../fake_controller.h"

namespace esphome::it8951::testing {
namespace {

constexpr uint16_t WIDTH = 64;
constexpr uint16_t HEIGHT = 32;

struct Rig {
  explicit Rig(bool direct) : controller(&busy, WIDTH, HEIGHT), display(WIDTH, HEIGHT, direct) {
    this->display.install(&this->controller, &this->busy, &this->reset);
  }
  // Starts the display and lets the handshake finish
  void boot() {
    this->display.start();
    ASSERT_TRUE(this->display.run_until_idle());
    ASSERT_TRUE(this->display.initialised());
  }
  // Index of the first command `cmd` at or after `from`
  size_t find(uint16_t cmd, size_t from = 0) const {
    const auto &c = this->controller.commands;
    return std::find(c.begin() + from, c.end(), cmd) - c.begin();
  }

  FakeBusyPin busy;
  FakeResetPin reset;
  FakeController controller;
  TestDisplay display;
};

/// The handshake runs the controller, turns on packed writes, reads DevInfo and sets VCOM, and every transaction
/// waits for HW_RDY, which the controller drops after each one.
TEST(IT8951Controller, StartupHandshakeWaitsForHwRdy) {
  Rig rig(true);
  rig.boot();

  EXPECT_EQ(rig.reset.resets, 1);
  EXPECT_EQ(rig.display.initialised_calls, 1);
  ASSERT_GE(rig.controller.commands.size(), 3u);
  EXPECT_EQ(rig.controller.commands[0], TCON_SYS_RUN);
  EXPECT_LT(rig.find(TCON_REG_WR), rig.find(I80_CMD_GET_DEV_INFO));
  EXPECT_LT(rig.find(I80_CMD_GET_DEV_INFO), rig.find(I80_CMD_VCOM));
  EXPECT_EQ(rig.controller.vcom_words, (std::vector<uint16_t>{I80_CMD_VCOM_WRITE, 2300}));
  EXPECT_EQ(rig.controller.busy_violations, 0);
}

/// LUTAFSR can read 0 for a moment after the display command, before the waveform starts. Direct draw must stay busy
/// until the waveform has really finished, since LVGL draws into image memory as soon as it goes idle.
TEST(IT8951Controller, DirectDrawStaysBusyUntilTheWaveformHasRun) {
  Rig rig(true);
  rig.boot();
  rig.controller.zero_reads_before_start = 3;
  rig.controller.waveform_reads = 5;

  rig.display.draw(0, 0, 16, 8);
  rig.display.update();
  ASSERT_TRUE(rig.display.run_until_idle());

  ASSERT_EQ(rig.controller.displays.size(), 1u);
  EXPECT_FALSE(rig.controller.waveform_running()) << "went idle while the waveform could still read image memory";
  EXPECT_TRUE(rig.display.load(0, 0, 16, 8));
  EXPECT_FALSE(rig.controller.loads.back().during_waveform);
  EXPECT_EQ(rig.controller.busy_violations, 0);
}

/// A load sends LISAR, the area in the pixel format's units, the rows, then LD_IMG_END.
TEST(IT8951Controller, LoadSendsAreaRowsAndEnd) {
  Rig rig(true);
  rig.boot();
  rig.controller.commands.clear();

  ASSERT_TRUE(rig.display.load(16, 4, 32, 8));

  ASSERT_EQ(rig.controller.loads.size(), 1u);
  const Load &load = rig.controller.loads[0];
  EXPECT_EQ(load.format, (LDIMG_B_ENDIAN << 8) | (PIXEL_4BPP << 4));
  EXPECT_EQ(load.x, 16);
  EXPECT_EQ(load.w, 32);
  EXPECT_EQ(load.h, 8);
  EXPECT_EQ(load.bytes, 32u / 2 * 8);
  EXPECT_EQ(rig.controller.commands.back(), TCON_LD_IMG_END);
  EXPECT_EQ(rig.controller.regs[LISAR], 0x1234);
  EXPECT_EQ(rig.controller.regs[LISAR + 2], 0x0012);
  EXPECT_EQ(rig.controller.busy_violations, 0);
}

/// clean drives every pixel to white in 1bpp mode with a full-screen GC16, puts the display registers back once that
/// waveform has finished, then presents with the waveform asked for.
TEST(IT8951Controller, CleanRunsBeforeThePresentAndRestoresTheRegisters) {
  Rig rig(true);
  rig.boot();
  rig.controller.zero_reads_before_start = 2;

  rig.display.refresh_now(UPDATE_MODE_DU, true);
  ASSERT_TRUE(rig.display.run_until_idle());

  ASSERT_EQ(rig.controller.displays.size(), 2u);
  const DisplayCommand &clean = rig.controller.displays[0];
  EXPECT_EQ(clean.mode, UPDATE_MODE_GC16);
  EXPECT_EQ(clean.w, WIDTH);
  EXPECT_EQ(clean.h, HEIGHT);
  EXPECT_EQ(clean.up1sr, 0x0020 | UP1SR_1BPP);
  EXPECT_EQ(clean.bgvr, 0xFFFF);
  const DisplayCommand &present = rig.controller.displays[1];
  EXPECT_EQ(present.mode, UPDATE_MODE_DU);
  EXPECT_EQ(present.w, WIDTH);
  EXPECT_EQ(present.up1sr, 0x0020) << "1bpp mode left on for the grayscale present";
  EXPECT_EQ(present.bgvr, 0x0000);
  EXPECT_EQ(rig.controller.busy_violations, 0);
}

/// With invert_colors the background, and so the clean level, is black, as for clear().
TEST(IT8951Controller, CleanUsesTheBackgroundLevel) {
  Rig rig(true);
  rig.display.set_invert_colors(true);
  rig.boot();

  rig.display.refresh_now(UPDATE_MODE_NONE, true);
  ASSERT_TRUE(rig.display.run_until_idle());

  ASSERT_EQ(rig.controller.displays.size(), 2u);
  EXPECT_EQ(rig.controller.displays[0].bgvr, 0x0000);
  EXPECT_EQ(rig.controller.displays[1].mode, UPDATE_MODE_GC16) << "refresh defaults to GC16";
}

/// A request made while paused, or queued before the pause, waits for resume, which presents it once with the
/// waveform it names.
TEST(IT8951Controller, PauseHoldsRequestsAndResumePicksTheWaveform) {
  Rig rig(true);
  rig.boot();

  rig.display.draw(0, 0, 32, 8);
  rig.display.update();
  rig.display.run_for(2);  // the present starts
  rig.display.draw(32, 8, 32, 8);
  rig.display.update();  // queued behind it
  rig.display.set_refresh_paused(true);
  ASSERT_TRUE(rig.display.run_until_idle());
  EXPECT_EQ(rig.controller.displays.size(), 1u) << "the queued request ran while paused";

  rig.display.update();
  rig.display.run_for(200);
  EXPECT_EQ(rig.controller.displays.size(), 1u) << "a request made while paused ran";

  rig.display.set_refresh_paused(false, UPDATE_MODE_DU);
  ASSERT_TRUE(rig.display.run_until_idle());
  ASSERT_EQ(rig.controller.displays.size(), 2u);
  EXPECT_EQ(rig.controller.displays[1].mode, UPDATE_MODE_DU);
  EXPECT_EQ(rig.controller.displays[1].x, 32);
}

/// on_idle() runs once the update in progress has finished and before the next one starts, and also while paused, so
/// a fill asked for during an update lands after that waveform and before what follows it.
TEST(IT8951Controller, IdleHookRunsBetweenUpdates) {
  Rig rig(true);
  rig.boot();

  rig.display.draw(0, 0, 16, 8);
  rig.display.update();
  rig.display.run_for(2);  // the present starts
  rig.display.load_when_idle();
  rig.display.refresh_now(UPDATE_MODE_INIT);
  ASSERT_TRUE(rig.display.run_until_idle());

  ASSERT_EQ(rig.controller.displays.size(), 2u);
  ASSERT_EQ(rig.controller.loads.size(), 1u);
  EXPECT_FALSE(rig.controller.loads[0].during_waveform);
  const size_t first = rig.find(I80_CMD_DPY_BUF_AREA);
  const size_t load = rig.find(TCON_LD_IMG_AREA);
  EXPECT_LT(first, load);
  EXPECT_LT(load, rig.find(I80_CMD_DPY_BUF_AREA, first + 1));
  EXPECT_EQ(rig.controller.displays[1].mode, UPDATE_MODE_INIT);

  rig.display.set_refresh_paused(true);
  rig.display.load_when_idle();
  ASSERT_TRUE(rig.display.run_until_idle());
  EXPECT_EQ(rig.controller.loads.size(), 2u) << "the hook did not run while paused";
  EXPECT_EQ(rig.controller.displays.size(), 2u);
}

/// Scripts compose under a standing pause and present with resume (or refresh) followed at once by pause. That
/// present runs even though the pause comes before it starts; the pause holds only what is requested after it.
TEST(IT8951Controller, ResumeThenPausePresentsTheFrame) {
  Rig rig(true);
  rig.boot();
  rig.display.draw(0, 0, 16, 8);
  rig.display.update();  // the full first update after boot
  ASSERT_TRUE(rig.display.run_until_idle());
  rig.display.set_refresh_paused(true);

  rig.display.draw(0, 0, 32, 8);
  rig.display.update();  // LVGL's request at the end of a render
  rig.display.set_refresh_paused(false, UPDATE_MODE_DU);
  rig.display.set_refresh_paused(true);
  ASSERT_TRUE(rig.display.run_until_idle());
  ASSERT_EQ(rig.controller.displays.size(), 2u) << "resume then pause presented nothing";
  EXPECT_EQ(rig.controller.displays[1].mode, UPDATE_MODE_DU);

  rig.display.refresh_now(UPDATE_MODE_DU, true);
  rig.display.set_refresh_paused(true);
  ASSERT_TRUE(rig.display.run_until_idle());
  ASSERT_EQ(rig.controller.displays.size(), 4u) << "refresh then pause presented nothing";
  EXPECT_EQ(rig.controller.displays[3].mode, UPDATE_MODE_DU);

  rig.display.draw(0, 0, 32, 8);
  rig.display.update();
  rig.display.run_for(200);
  EXPECT_EQ(rig.controller.displays.size(), 4u) << "a request made while paused ran";
}

/// On monochrome the driver uses DU between full updates, but a waveform that was asked for is used as it is.
TEST(IT8951Controller, MonochromeKeepsANamedWaveform) {
  Rig rig(true);
  rig.display.set_grayscale(false);
  rig.boot();

  rig.display.draw(0, 0, 16, 16);
  rig.display.update();  // the first update is a full one
  ASSERT_TRUE(rig.display.run_until_idle());
  rig.display.draw(0, 0, 16, 16);
  rig.display.update();
  ASSERT_TRUE(rig.display.run_until_idle());
  rig.display.draw(0, 0, 16, 16);
  rig.display.update_mode(UPDATE_MODE_GC16);
  ASSERT_TRUE(rig.display.run_until_idle());

  ASSERT_EQ(rig.controller.displays.size(), 3u);
  EXPECT_EQ(rig.controller.displays[0].mode, UPDATE_MODE_GC16);
  EXPECT_EQ(rig.controller.displays[0].w, WIDTH);
  EXPECT_EQ(rig.controller.displays[1].mode, UPDATE_MODE_DU);
  EXPECT_EQ(rig.controller.displays[1].w, 32) << "a partial area is snapped to 32 pixels";
  EXPECT_EQ(rig.controller.displays[2].mode, UPDATE_MODE_GC16);
  EXPECT_EQ(rig.controller.displays[2].up1sr & UP1SR_1BPP, UP1SR_1BPP);
  EXPECT_EQ(rig.controller.displays[2].bgvr, 0xFF00);
}

/// With sleep_when_done the controller sleeps once the waveform has finished, and the next update wakes it before
/// reading any register, since a sleeping controller returns frozen values.
TEST(IT8951Controller, SleepsAfterTheWaveformAndWakesBeforeReading) {
  Rig rig(false);
  rig.display.set_sleep_when_done(true);
  rig.boot();

  rig.display.draw(0, 0, 32, 8);
  rig.display.update();
  ASSERT_TRUE(rig.display.run_until_idle());
  EXPECT_TRUE(rig.controller.asleep);
  EXPECT_FALSE(rig.controller.waveform_running()) << "slept before the waveform had finished";

  const size_t before = rig.controller.commands.size();
  rig.display.draw(0, 0, 32, 8);
  rig.display.update();
  ASSERT_TRUE(rig.display.run_until_idle());
  EXPECT_EQ(rig.controller.commands[before], TCON_SYS_RUN);
  EXPECT_EQ(rig.controller.reads_while_asleep, 0);
  EXPECT_EQ(rig.controller.busy_violations, 0);
}

/// The buffered class streams the update area into image memory before the display command.
TEST(IT8951Controller, BufferedTransfersThenDisplays) {
  Rig rig(false);
  rig.boot();

  rig.display.draw(40, 2, 10, 4);
  rig.display.update();
  ASSERT_TRUE(rig.display.run_until_idle());

  ASSERT_EQ(rig.controller.loads.size(), 1u);
  ASSERT_EQ(rig.controller.displays.size(), 1u);
  EXPECT_EQ(rig.controller.loads[0].bytes, static_cast<size_t>(WIDTH / 2 * HEIGHT)) << "the first update is full";
  EXPECT_LT(rig.find(TCON_LD_IMG_END), rig.find(I80_CMD_DPY_BUF_AREA));
}

/// A controller that keeps HW_RDY low is reset; the handshake runs again, on_initialised() is called again, and the
/// warning clears once an update has run.
TEST(IT8951Controller, StuckControllerIsReset) {
  Rig rig(true);
  rig.boot();

  rig.busy.stuck = true;
  rig.display.draw(0, 0, 16, 8);
  rig.display.update();
  rig.display.run_for(6000);
  EXPECT_EQ(rig.reset.resets, 2);
  EXPECT_FALSE(rig.display.initialised());
  EXPECT_TRUE(rig.display.status_has_warning());

  rig.busy.stuck = false;
  ASSERT_TRUE(rig.display.run_until_idle());
  EXPECT_TRUE(rig.display.initialised());
  EXPECT_EQ(rig.display.initialised_calls, 2);

  rig.display.draw(0, 0, 16, 8);
  rig.display.update();
  ASSERT_TRUE(rig.display.run_until_idle());
  EXPECT_FALSE(rig.display.status_has_warning());
}

/// A display engine that never finishes, while the controller still answers, is reset too.
TEST(IT8951Controller, WaveformThatNeverEndsIsReset) {
  Rig rig(true);
  rig.boot();

  rig.controller.waveform_reads = 60000;
  rig.display.draw(0, 0, 16, 8);
  rig.display.update();
  rig.display.run_for(16000);
  EXPECT_EQ(rig.reset.resets, 2);
  EXPECT_TRUE(rig.display.status_has_warning());

  rig.controller.waveform_reads = 3;
  ASSERT_TRUE(rig.display.run_until_idle());
  rig.display.draw(0, 0, 16, 8);
  rig.display.update();
  ASSERT_TRUE(rig.display.run_until_idle());
  EXPECT_FALSE(rig.display.status_has_warning());
}

/// A display engine that sticks on every waveform uses up the resets, even though each reset frees it for a while.
TEST(IT8951Controller, WaveformThatAlwaysSticksUsesUpTheResets) {
  Rig rig(true);
  rig.boot();

  rig.controller.waveform_reads = 60000;
  for (int i = 0; i < 4 && !rig.display.is_failed(); i++) {
    rig.display.draw(0, 0, 16, 8);
    rig.display.update();
    rig.display.run_for(20000);
  }
  EXPECT_TRUE(rig.display.is_failed());
  EXPECT_EQ(rig.reset.resets, 4) << "the boot reset and three recoveries";
}

/// The buffered class does not wait for its waveforms, except after a reset, so an engine that sticks after every
/// reset uses up the resets there too.
TEST(IT8951Controller, BufferedWaveformThatAlwaysSticksUsesUpTheResets) {
  Rig rig(false);
  rig.boot();

  rig.controller.waveform_reads = 60000;
  for (int i = 0; i < 6 && !rig.display.is_failed(); i++) {
    rig.display.draw(0, 0, 16, 8);
    rig.display.update();
    rig.display.run_for(20000);
  }
  EXPECT_TRUE(rig.display.is_failed());
  EXPECT_EQ(rig.reset.resets, 4) << "the boot reset and three recoveries";
}

/// Idle, the loop can be off for longer than 2^31 ms; an old deadline then must not hold the next update back.
TEST(IT8951Controller, UpdateAfterAVeryLongIdle) {
  Rig rig(true);
  rig.boot();
  rig.display.draw(0, 0, 16, 8);
  rig.display.update();
  ASSERT_TRUE(rig.display.run_until_idle());

  rig.display.now += 0x80000000u + 10;
  rig.display.draw(0, 0, 16, 8);
  rig.display.update();
  ASSERT_TRUE(rig.display.run_until_idle(1000));
  EXPECT_EQ(rig.controller.displays.size(), 2u);
}

/// A controller that completes the handshake but fails right after it (at the configured speed, say) still uses up
/// the resets, rather than being reset forever.
TEST(IT8951Controller, FailureAfterTheHandshakeUsesUpTheResets) {
  Rig rig(true);
  rig.display.fail_after_initialised = true;
  rig.display.start();
  rig.display.run_for(30000);

  EXPECT_TRUE(rig.display.is_failed());
  EXPECT_EQ(rig.reset.resets, 4) << "the boot reset and three recoveries";
}

/// Once the resets are used up the component is failed for good: it stays failed, even though the driver stops its
/// own state machine, and ignores later requests.
TEST(IT8951Controller, GivesUpAfterThreeResets) {
  Rig rig(true);
  rig.boot();

  rig.busy.stuck = true;
  rig.display.draw(0, 0, 16, 8);
  rig.display.update();
  rig.display.run_for(30000);
  EXPECT_TRUE(rig.display.is_failed());
  EXPECT_EQ(rig.reset.resets, 4) << "the boot reset and three recoveries";

  rig.busy.stuck = false;
  const size_t commands = rig.controller.commands.size();
  rig.display.update();
  rig.display.refresh_now(UPDATE_MODE_GC16);
  EXPECT_TRUE(rig.display.is_failed());
  EXPECT_FALSE(rig.display.is_idle()) << "the failed state was overwritten";
  EXPECT_EQ(rig.controller.commands.size(), commands);
}

/// Giving up from the idle hook leaves the component failed, rather than taken out of the loop as idle.
TEST(IT8951Controller, GivingUpWhileIdleStaysFailed) {
  Rig rig(true);
  rig.boot();

  rig.display.fail_when_idle = true;
  rig.display.update();
  rig.display.run_for(10000);
  EXPECT_TRUE(rig.display.is_failed());
  EXPECT_EQ(rig.reset.resets, 4) << "the boot reset and three recoveries";
  EXPECT_FALSE(rig.display.is_idle()) << "the failed state was overwritten";
}

/// A mode number from a lambda that is not a waveform is replaced by the driver's choice.
TEST(IT8951Controller, UnknownModeFallsBackToTheDefault) {
  Rig rig(true);
  rig.boot();

  rig.display.draw(0, 0, 16, 8);
  rig.display.update_mode(static_cast<UpdateMode>(42));
  ASSERT_TRUE(rig.display.run_until_idle());

  ASSERT_EQ(rig.controller.displays.size(), 1u);
  EXPECT_EQ(rig.controller.displays[0].mode, UPDATE_MODE_GC16);
}

}  // namespace
}  // namespace esphome::it8951::testing
