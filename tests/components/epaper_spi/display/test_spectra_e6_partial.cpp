#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "../common.h"
#include "esphome/components/epaper_spi/epaper_spi_spectra_e6.h"

namespace esphome::epaper_spi::testing {
namespace {

using Bytes = std::vector<uint8_t>;

/// Reaches the protected EPaperBase members of the final EPaperSpectraE6 driver.
class EPaperBaseAccess : public EPaperBase {
 public:
  static void install(EPaperSpectraE6 &display, spi::SPIDelegate *delegate, RecordingPin *dc,
                      SwitchableBusyPin *busy = nullptr, uint8_t full_update_every = 1) {
    display.*&EPaperBaseAccess::delegate_ = delegate;
    display.set_dc_pin(dc);
    if (busy != nullptr) {
      display.set_busy_pin(busy);
    }
    display.set_full_update_every(full_update_every);
    display.set_auto_clear(false);
    ASSERT_TRUE((display.*&EPaperBaseAccess::init_buffer_)(display.*&EPaperBaseAccess::buffer_length_));
    display.*&EPaperBaseAccess::busy_timeout_seconds_ = 0;
  }

  static void loop_until_idle(EPaperSpectraE6 &display) {
    const uint32_t deadline = millis() + 2000;
    while (display.is_updating() && millis() < deadline) {
      display.loop();
    }
    ASSERT_FALSE(display.is_updating()) << "display did not return to IDLE";
  }

  static void run_full_update(EPaperSpectraE6 &display) {
    display.update();
    loop_until_idle(display);
  }

  static void run_abandoned_update(EPaperSpectraE6 &display, SwitchableBusyPin &busy) {
    display.update();
    const uint32_t deadline = millis() + 2000;
    while (display.*&EPaperBaseAccess::state_ <= EPaperState::TRANSFER_DATA && millis() < deadline) {
      display.loop();
    }
    ASSERT_EQ(display.*&EPaperBaseAccess::state_, EPaperState::POWER_ON);
    busy.busy = true;
    loop_until_idle(display);
    busy.busy = false;
  }

  static void set_buffer_byte(EPaperSpectraE6 &display, size_t index, uint8_t value) {
    (display.*&EPaperBaseAccess::buffer_)[index] = value;
  }

  static uint8_t buffer_byte(const EPaperSpectraE6 &display, size_t index) {
    return (display.*&EPaperBaseAccess::buffer_)[index];
  }

  static void draw_pixel(EPaperSpectraE6 &display, int x, int y, Color color) {
    static_cast<display::Display &>(display).draw_pixel_at(x, y, color);
  }

  static EPaperState state(const EPaperSpectraE6 &display) { return display.*&EPaperBaseAccess::state_; }
  static uint8_t update_count(const EPaperSpectraE6 &display) { return display.*&EPaperBaseAccess::update_count_; }
  static bool shown_hash_valid(const EPaperSpectraE6 &display) { return display.*&EPaperBaseAccess::shown_hash_valid_; }
  static bool full_update_requested(const EPaperSpectraE6 &display) {
    return display.*&EPaperBaseAccess::full_update_requested_;
  }
  static void stop_fast_loop(EPaperSpectraE6 &display) { (display.*&EPaperBaseAccess::high_frequency_loop_).stop(); }
};

class SpectraE6Fixture {
 public:
  SpectraE6Fixture(uint16_t width, uint16_t height, uint32_t row_transfer_ms = 0, uint8_t full_update_every = 1)
      : display("test", width, height, nullptr, 0), bus(&this->dc, row_transfer_ms) {
    EPaperBaseAccess::install(this->display, &this->bus, &this->dc, &this->busy, full_update_every);
  }

  ~SpectraE6Fixture() { EPaperBaseAccess::stop_fast_loop(this->display); }

  EPaperSpectraE6 display;
  RecordingPin dc;
  SwitchableBusyPin busy;
  RecordingDelegate bus;
};

size_t count_cmd(const Bytes &commands, uint8_t cmd) { return std::count(commands.begin(), commands.end(), cmd); }

TEST(EPaperSpectraE6Partial, RejectsBeforeBaselineFullUpdate) {
  SpectraE6Fixture fix(16, 4);

  EXPECT_FALSE(fix.display.partial_update(0, 0, 8, 2));
  EXPECT_FALSE(fix.display.is_updating());
  EXPECT_TRUE(fix.bus.commands.empty());
}

TEST(EPaperSpectraE6Partial, RejectsWhileBusy) {
  SpectraE6Fixture fix(16, 4);
  EPaperBaseAccess::run_full_update(fix.display);
  fix.bus.clear();

  EPaperBaseAccess::draw_pixel(fix.display, 0, 0, Color::BLACK);
  fix.display.update();
  ASSERT_TRUE(fix.display.is_updating());

  EXPECT_FALSE(fix.display.partial_update(0, 0, 8, 2));
  EPaperBaseAccess::loop_until_idle(fix.display);
}

TEST(EPaperSpectraE6Partial, RejectsWhenFullUpdatePendingOrAfterBusyTimeout) {
  SpectraE6Fixture fix(16, 4);
  EPaperBaseAccess::run_full_update(fix.display);

  fix.display.request_full_update();
  EXPECT_FALSE(fix.display.partial_update(0, 0, 8, 2));

  // A normal update consumes the pending full update and restores partial eligibility.
  EPaperBaseAccess::run_full_update(fix.display);
  EXPECT_FALSE(EPaperBaseAccess::full_update_requested(fix.display));

  // A busy-pin timeout abandons the update and sets full_update_requested_.
  EPaperBaseAccess::draw_pixel(fix.display, 0, 0, Color::BLACK);
  EPaperBaseAccess::run_abandoned_update(fix.display, fix.busy);
  EXPECT_TRUE(EPaperBaseAccess::full_update_requested(fix.display));
  EXPECT_FALSE(fix.display.partial_update(0, 0, 8, 2));

  // Completing a full recovery update allows partials again.
  EPaperBaseAccess::run_full_update(fix.display);
  EXPECT_TRUE(fix.display.partial_update(0, 0, 8, 2));
  EPaperBaseAccess::loop_until_idle(fix.display);
}

TEST(EPaperSpectraE6Partial, RejectsInvalidOrOutOfBoundsRectangles) {
  SpectraE6Fixture fix(16, 4);
  EPaperBaseAccess::run_full_update(fix.display);

  EXPECT_FALSE(fix.display.partial_update(0, 0, 0, 2));
  EXPECT_FALSE(fix.display.partial_update(0, 0, 4, 0));
  EXPECT_FALSE(fix.display.partial_update(0, 0, -4, 2));
  EXPECT_FALSE(fix.display.partial_update(16, 0, 4, 2));
  EXPECT_FALSE(fix.display.partial_update(0, 4, 4, 2));
  EXPECT_FALSE(fix.display.partial_update(-4, 0, 4, 2));
}

TEST(EPaperSpectraE6Partial, ClipsAlignsTo4PixelsAndStreamsExpectedSequence) {
  // 16x4 -> 8 bytes per row, 32 bytes total.
  SpectraE6Fixture fix(16, 4);
  EPaperBaseAccess::run_full_update(fix.display);
  fix.bus.clear();

  // Fill buffer with distinct per-byte markers so the exact slice is verified.
  for (size_t i = 0; i != 32; i++) {
    EPaperBaseAccess::set_buffer_byte(fix.display, i, static_cast<uint8_t>(0xA0 + i));
  }

  // Logical x=5..8 (w=4), y=1..2 (h=2).
  // Widening x=[5..8] outward to 4-pixel granularity yields [4..11] (partial_x=4, partial_w=8).
  ASSERT_TRUE(fix.display.partial_update(5, 1, 4, 2));
  EPaperBaseAccess::loop_until_idle(fix.display);

  // Window command 0x83 is sent twice (before 0x10 data transfer and before 0x50/0x12 refresh).
  EXPECT_EQ(count_cmd(fix.bus.commands, 0x83), 2u);
  const Bytes expected_window{
      0x00, 0x04,  // x_start = 4
      0x00, 0x0B,  // x_end = 11 (inclusive)
      0x00, 0x01,  // y_start = 1
      0x00, 0x02,  // y_end = 2 (inclusive)
      0x01,
  };
  Bytes double_window = expected_window;
  double_window.insert(double_window.end(), expected_window.begin(), expected_window.end());
  EXPECT_EQ(fix.bus.data[0x83], double_window);

  // Pixel data for rows 1..2, bytes [2..5] of each 8-byte row (no 0x00 prefix byte).
  const Bytes expected_pixels{
      0xA0 + 8 + 2,  0xA0 + 8 + 3,  0xA0 + 8 + 4,  0xA0 + 8 + 5,
      0xA0 + 16 + 2, 0xA0 + 16 + 3, 0xA0 + 16 + 4, 0xA0 + 16 + 5,
  };
  EXPECT_EQ(fix.bus.data[0x10], expected_pixels);

  // CDI float 0x50 = 0xFF and refresh 0x12 = 0x00.
  EXPECT_EQ(fix.bus.data[0x50], (Bytes{0xFF}));
  EXPECT_EQ(fix.bus.data[0x12], (Bytes{0x00}));

  // Verify clipping to canvas bounds: (-2, 2, 5, 10) clips to x=[0..2] (aligned [0..3]), y=[2..3].
  fix.bus.clear();
  ASSERT_TRUE(fix.display.partial_update(-2, 2, 5, 10));
  EPaperBaseAccess::loop_until_idle(fix.display);
  const Bytes clipped_window{
      0x00, 0x00,  // x_start = 0
      0x00, 0x03,  // x_end = 3
      0x00, 0x02,  // y_start = 2
      0x00, 0x03,  // y_end = 3
      0x01,
  };
  Bytes double_clipped = clipped_window;
  double_clipped.insert(double_clipped.end(), clipped_window.begin(), clipped_window.end());
  EXPECT_EQ(fix.bus.data[0x83], double_clipped);
  EXPECT_EQ(fix.bus.data[0x10].size(), 4u);
}

TEST(EPaperSpectraE6Partial, MapsLogicalWindowThroughRotation) {
  // Physical 16x8 panel rotated 90 degrees -> logical 8x16 (SWAP_XY | MIRROR_X).
  SpectraE6Fixture fix(16, 8);
  fix.display.set_rotation(DISPLAY_ROTATION_90_DEGREES);
  EPaperBaseAccess::run_full_update(fix.display);
  fix.bus.clear();

  // Draw a black pixel at logical (1, 2) -> physical x = 16 - 2 - 1 = 13, y = 1.
  // Physical byte in 16x8 (8 bytes/row): row 1, pixel 13 -> byte 1*8 + 13/2 = 14, low nibble (BLACK=0, WHITE=1 ->
  // 0x10).
  EPaperBaseAccess::draw_pixel(fix.display, 1, 2, Color::BLACK);

  // Logical window (x=1, y=2, w=3, h=4) maps to physical x=[10..13], y=[1..3].
  // 4-pixel X alignment widens [10..13] to [8..15] -> partial_x=8, partial_w=8, partial_y=1, partial_h=3.
  ASSERT_TRUE(fix.display.partial_update(1, 2, 3, 4));
  EPaperBaseAccess::loop_until_idle(fix.display);

  const Bytes expected_window{
      0x00, 0x08,  // x_start = 8
      0x00, 0x0F,  // x_end = 15
      0x00, 0x01,  // y_start = 1
      0x00, 0x03,  // y_end = 3
      0x01,
  };
  Bytes double_window = expected_window;
  double_window.insert(double_window.end(), expected_window.begin(), expected_window.end());
  EXPECT_EQ(fix.bus.data[0x83], double_window);

  // 3 rows * 4 bytes/row = 12 bytes; row 0 byte 2 (pixel 12..13) holds the black pixel (0x10).
  ASSERT_EQ(fix.bus.data[0x10].size(), 12u);
  EXPECT_EQ(fix.bus.data[0x10][2], 0x10);
}

TEST(EPaperSpectraE6Partial, TransferYieldsAcrossLoopsWhenTimeSliced) {
  // 32x16 panel -> full partial window is 16 bytes/row * 16 rows = 256 bytes (> MAX_TRANSFER_SIZE=128).
  SpectraE6Fixture fix(32, 16, MAX_TRANSFER_TIME + 5);
  EPaperBaseAccess::run_full_update(fix.display);
  fix.bus.clear();

  ASSERT_TRUE(fix.display.partial_update(0, 0, 32, 16));
  EPaperBaseAccess::loop_until_idle(fix.display);

  EXPECT_EQ(count_cmd(fix.bus.commands, 0x10), 1u);
  EXPECT_EQ(fix.bus.data[0x10].size(), 256u);
}

TEST(EPaperSpectraE6Partial, PreservesOutOfWindowEditsAndFrameHash) {
  // 16x4 panel, full_update_every=3 to exercise frame-hash skip logic and cadence preservation.
  SpectraE6Fixture fix(16, 4, 0, 3);
  EPaperBaseAccess::run_full_update(fix.display);
  ASSERT_EQ(EPaperBaseAccess::update_count(fix.display), 1);
  ASSERT_TRUE(EPaperBaseAccess::shown_hash_valid(fix.display));

  // Unchanged frame must still run when partial_update() is explicitly requested.
  fix.bus.clear();
  ASSERT_TRUE(fix.display.partial_update(0, 0, 4, 2));
  EPaperBaseAccess::loop_until_idle(fix.display);
  EXPECT_EQ(count_cmd(fix.bus.commands, 0x12), 1u);
  EXPECT_EQ(EPaperBaseAccess::update_count(fix.display), 1) << "partial consumed full_update_every cadence";
  EXPECT_FALSE(EPaperBaseAccess::shown_hash_valid(fix.display)) << "partial marked whole frame hash valid";

  // Draw inside window A (x=0..3, y=0) AND outside window B (x=12, y=3), then partial-refresh A only.
  EPaperBaseAccess::draw_pixel(fix.display, 0, 0, Color::BLACK);
  EPaperBaseAccess::draw_pixel(fix.display, 12, 3, Color(255, 0, 0));
  fix.bus.clear();
  ASSERT_TRUE(fix.display.partial_update(0, 0, 4, 1));
  EPaperBaseAccess::loop_until_idle(fix.display);
  EXPECT_EQ(fix.bus.data[0x10].size(), 2u);
  EXPECT_FALSE(EPaperBaseAccess::shown_hash_valid(fix.display));
  EXPECT_EQ(EPaperBaseAccess::update_count(fix.display), 1);

  // Subsequent normal update() with auto_clear_enabled=false and no new drawing must NOT be skipped
  // (neither by empty dirty bounds nor by matching shown_hash_), so out-of-window edit B reaches panel.
  fix.bus.clear();
  EPaperBaseAccess::run_full_update(fix.display);
  EXPECT_EQ(count_cmd(fix.bus.commands, 0x83), 0u) << "normal update ran as partial";
  EXPECT_EQ(fix.bus.data[0x10].size(), 32u) << "out-of-window edit was skipped";
  // Row 3, x=12 -> byte 3*8 + 6 = 30, high nibble = RED (3), low nibble = WHITE (1) -> 0x31.
  EXPECT_EQ(fix.bus.data[0x10][30], 0x31);
}

TEST(EPaperSpectraE6Partial, RejectsNonMultipleOf4Width) {
  // Generic Spectra-E6 width 18 (even, not multiple of 4) breaks 4-pixel window granularity.
  SpectraE6Fixture fix18(18, 4);
  EPaperBaseAccess::run_full_update(fix18.display);
  fix18.bus.clear();
  EXPECT_FALSE(fix18.display.partial_update(0, 0, 8, 2));
  EXPECT_FALSE(fix18.display.is_updating());
  EXPECT_TRUE(fix18.bus.commands.empty());

  // Odd width 17 also breaks packed 4bpp row stride (width / 2).
  SpectraE6Fixture fix17(17, 4);
  EPaperBaseAccess::run_full_update(fix17.display);
  fix17.bus.clear();
  EXPECT_FALSE(fix17.display.partial_update(0, 0, 8, 2));
  EXPECT_FALSE(fix17.display.is_updating());
  EXPECT_TRUE(fix17.bus.commands.empty());
}

TEST(EPaperSpectraE6Partial, FullUpdateRequestAfterPartialQueuesPromotesToFull) {
  SpectraE6Fixture fix(16, 4, 0, 3);
  EPaperBaseAccess::run_full_update(fix.display);
  ASSERT_EQ(EPaperBaseAccess::update_count(fix.display), 1);
  ASSERT_TRUE(EPaperBaseAccess::shown_hash_valid(fix.display));

  fix.bus.clear();
  ASSERT_TRUE(fix.display.partial_update(0, 0, 4, 2));
  ASSERT_EQ(EPaperBaseAccess::state(fix.display), EPaperState::UPDATE);

  // Requesting a full update after partial_update() queued UPDATE must promote this update to full.
  fix.display.request_full_update();
  EPaperBaseAccess::loop_until_idle(fix.display);

  EXPECT_EQ(count_cmd(fix.bus.commands, 0x83), 0u) << "promoted full update must not emit partial window";
  EXPECT_EQ(count_cmd(fix.bus.commands, 0x50), 0u) << "promoted full update must not emit partial CDI";
  EXPECT_EQ(count_cmd(fix.bus.commands, 0x12), 1u);
  EXPECT_EQ(fix.bus.data[0x10].size(), 32u);
  EXPECT_FALSE(EPaperBaseAccess::full_update_requested(fix.display));
  EXPECT_EQ(EPaperBaseAccess::update_count(fix.display), 1);
  EXPECT_TRUE(EPaperBaseAccess::shown_hash_valid(fix.display));

  // Subsequent partial update is accepted cleanly.
  fix.bus.clear();
  EXPECT_TRUE(fix.display.partial_update(0, 0, 4, 2));
  EPaperBaseAccess::loop_until_idle(fix.display);
  EXPECT_EQ(count_cmd(fix.bus.commands, 0x83), 2u);
}

TEST(EPaperSpectraE6Partial, FullUpdateRequestInsideRenderLambdaPromotesPartialToFull) {
  SpectraE6Fixture fix(16, 4, 0, 3);
  EPaperBaseAccess::run_full_update(fix.display);
  ASSERT_EQ(EPaperBaseAccess::update_count(fix.display), 1);
  ASSERT_TRUE(EPaperBaseAccess::shown_hash_valid(fix.display));

  bool request_in_lambda = true;
  fix.display.set_writer([&](display::Display &) {
    if (request_in_lambda) {
      request_in_lambda = false;
      fix.display.request_full_update();
    }
  });

  fix.bus.clear();
  ASSERT_TRUE(fix.display.partial_update(0, 0, 4, 2));
  EPaperBaseAccess::loop_until_idle(fix.display);

  EXPECT_FALSE(request_in_lambda);
  EXPECT_EQ(count_cmd(fix.bus.commands, 0x83), 0u) << "full update requested in lambda must not run partial window";
  EXPECT_EQ(count_cmd(fix.bus.commands, 0x50), 0u) << "full update requested in lambda must not emit partial CDI";
  EXPECT_EQ(count_cmd(fix.bus.commands, 0x12), 1u);
  EXPECT_EQ(fix.bus.data[0x10].size(), 32u);
  EXPECT_FALSE(EPaperBaseAccess::full_update_requested(fix.display));
  EXPECT_EQ(EPaperBaseAccess::update_count(fix.display), 1);
  EXPECT_TRUE(EPaperBaseAccess::shown_hash_valid(fix.display));

  // Subsequent partial update is accepted cleanly.
  fix.bus.clear();
  EXPECT_TRUE(fix.display.partial_update(0, 0, 4, 2));
  EPaperBaseAccess::loop_until_idle(fix.display);
  EXPECT_EQ(count_cmd(fix.bus.commands, 0x83), 2u);
}

}  // namespace
}  // namespace esphome::epaper_spi::testing
