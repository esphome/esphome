#include <gtest/gtest.h>

#include <vector>

#include "../fake_controller.h"

namespace esphome::it8951::testing {
namespace {

constexpr uint16_t WIDTH = 64;
constexpr uint16_t HEIGHT = 32;

/// The direct-draw class itself on the fake controller, set up as for an LVGL display.
struct DirectRig {
  DirectRig() : controller(&busy, WIDTH, HEIGHT), display("test", WIDTH, HEIGHT, row.data()) {
    IT8951Access::install(this->display, &this->controller, &this->busy, &this->reset);
    // No lambda, so no clear before each update
    this->display.set_auto_clear(false);
  }
  void boot() {
    IT8951Access::start(this->display, this->now);
    ASSERT_TRUE(this->run_until_idle());
    ASSERT_TRUE(IT8951Access::initialised(this->display));
  }
  bool run_until_idle() { return IT8951Access::run_until_idle(this->display, this->now, 30000); }
  void run_for(uint32_t ms) { IT8951Access::run_for(this->display, this->now, ms); }
  // Flushes a block, as LVGL does
  void flush(int x, int y, int w, int h) {
    const std::vector<uint8_t> pixels(static_cast<size_t>(w) * h * 2);
    this->display.draw_pixels_at(x, y, w, h, pixels.data(), COLOR_BITNESS_565, true);
  }
  // Starts an update whose waveform runs for about a second
  void start_waveform() {
    this->controller.waveform_reads = 50;
    this->display.update();
    this->run_for(50);
    ASSERT_TRUE(this->controller.waveform_running());
  }

  FakeBusyPin busy;
  FakeResetPin reset;
  FakeController controller;
  std::vector<uint8_t> row = std::vector<uint8_t>(WIDTH);
  IT8951DirectDisplay display;
  uint32_t now{1000};
};

/// Once the controller is ready, image memory is cleared and LVGL is asked to draw everything; a block flushed while
/// the panel is idle goes straight into image memory.
TEST(IT8951Direct, StartupClearsImageMemoryAndAsksForARedraw) {
  DirectRig rig;
  rig.boot();

  ASSERT_EQ(rig.controller.loads.size(), 1u);
  EXPECT_EQ(rig.controller.loads[0].w, WIDTH);
  EXPECT_EQ(rig.controller.loads[0].h, HEIGHT);
  EXPECT_TRUE(rig.display.take_redraw_request());

  rig.flush(16, 4, 16, 8);
  ASSERT_EQ(rig.controller.loads.size(), 2u);
  EXPECT_EQ(rig.controller.loads[1].x, 16);
  EXPECT_EQ(rig.controller.loads[1].y, 4);
  EXPECT_EQ(rig.controller.loads[1].w, 16);
  EXPECT_EQ(rig.controller.loads[1].bytes, 16u / 2 * 8);
  EXPECT_FALSE(rig.display.take_redraw_request());
  EXPECT_EQ(rig.controller.busy_violations, 0);
}

/// A block flushed during a waveform is dropped, and LVGL is asked to draw again once the panel is free, rather than
/// the loop waiting for it.
TEST(IT8951Direct, BlockDuringAWaveformIsDrawnAgainAfterIt) {
  DirectRig rig;
  rig.boot();
  rig.display.take_redraw_request();
  rig.flush(0, 0, 16, 8);
  rig.start_waveform();
  const size_t loads = rig.controller.loads.size();

  rig.flush(16, 0, 16, 8);
  EXPECT_EQ(rig.controller.loads.size(), loads) << "loaded while the waveform could read image memory";
  EXPECT_TRUE(rig.display.take_redraw_request());

  ASSERT_TRUE(rig.run_until_idle());
  rig.flush(16, 0, 16, 8);
  ASSERT_EQ(rig.controller.loads.size(), loads + 1);
  EXPECT_FALSE(rig.controller.loads.back().during_waveform);
  EXPECT_EQ(rig.controller.busy_violations, 0);
}

/// A fill asked for during a waveform is written once that waveform has finished, before anything drawn after it: a
/// block that arrives while the fill waits is dropped and drawn again after the fill.
TEST(IT8951Direct, FillWaitsForTheWaveformAndKeepsItsOrder) {
  DirectRig rig;
  rig.boot();
  rig.display.take_redraw_request();
  rig.flush(0, 0, 16, 8);
  rig.start_waveform();
  const size_t loads = rig.controller.loads.size();

  rig.display.fill(Color::WHITE);
  EXPECT_EQ(rig.controller.loads.size(), loads) << "filled while the waveform could read image memory";

  // Up to the pass that ends the update: the panel is free, but the fill has not been written yet
  for (int i = 0; i < 5000 && IT8951Access::step(rig.display) != Step::STEP_IDLE; i++)
    rig.run_for(1);
  ASSERT_EQ(IT8951Access::step(rig.display), Step::STEP_IDLE);
  rig.flush(16, 0, 16, 8);
  EXPECT_EQ(rig.controller.loads.size(), loads) << "drawn before the fill, which would erase it";
  EXPECT_TRUE(rig.display.take_redraw_request());

  ASSERT_TRUE(rig.run_until_idle());
  ASSERT_EQ(rig.controller.loads.size(), loads + 1);
  EXPECT_EQ(rig.controller.loads.back().w, WIDTH) << "the fill";
  EXPECT_FALSE(rig.controller.loads.back().during_waveform);
  rig.flush(16, 0, 16, 8);
  EXPECT_EQ(rig.controller.loads.size(), loads + 2);
  EXPECT_EQ(rig.controller.busy_violations, 0);
}

/// A controller reset loses image memory: it is cleared again and LVGL is asked to draw everything.
TEST(IT8951Direct, ResetClearsImageMemoryAndAsksForARedraw) {
  DirectRig rig;
  rig.boot();
  rig.display.take_redraw_request();

  rig.busy.stuck = true;
  rig.display.update();
  rig.run_for(6000);
  EXPECT_EQ(rig.reset.resets, 2);
  const size_t loads = rig.controller.loads.size();

  rig.busy.stuck = false;
  ASSERT_TRUE(rig.run_until_idle());
  ASSERT_EQ(rig.controller.loads.size(), loads + 1);
  EXPECT_EQ(rig.controller.loads.back().w, WIDTH);
  EXPECT_EQ(rig.controller.loads.back().h, HEIGHT);
  EXPECT_TRUE(rig.display.take_redraw_request());
}

/// Once the component has given up, a block LVGL flushes is not sent to the controller.
TEST(IT8951Direct, NothingIsWrittenOnceFailed) {
  DirectRig rig;
  rig.boot();
  rig.controller.waveform_reads = 60000;
  for (int i = 0; i < 4 && !rig.display.is_failed(); i++) {
    rig.flush(0, 0, 16, 8);
    rig.display.update();
    rig.run_for(20000);
  }
  ASSERT_TRUE(rig.display.is_failed());

  const size_t loads = rig.controller.loads.size();
  rig.flush(0, 0, 16, 8);
  EXPECT_EQ(rig.controller.loads.size(), loads);
}

}  // namespace
}  // namespace esphome::it8951::testing
