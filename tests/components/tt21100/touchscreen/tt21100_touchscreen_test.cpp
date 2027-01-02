#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <vector>

#include "esphome/components/tt21100/touchscreen/tt21100.h"
#include "esphome/core/application.h"
#include "../common.h"

namespace esphome::tt21100::testing {

TEST(TT21100TouchscreenTest, SetupDoesNotFail) {
  ReportBus bus;
  TT21100Touchscreen hub;
  hub.set_i2c_bus(&bus);
  hub.set_interrupt_pin(nullptr);
  hub.setup();
  EXPECT_FALSE(hub.is_failed());
}

// Every read returns the start of `report`, so the 2-byte length read sees its length field.
class TouchReportBus final : public i2c::I2CBus {
 public:
  std::vector<uint8_t> report;

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    if (out_size == 0)
      return i2c::ERROR_OK;
    std::memset(out, 0, out_size);
    std::memcpy(out, this->report.data(), std::min(out_size, this->report.size()));
    return i2c::ERROR_OK;
  }
};

struct Record {
  uint8_t touch_id;
  uint16_t x;
  uint16_t y;
};

// A touch report: 7-byte header, then 10 bytes per record. In byte 1 of a record the touch ID is
// bits 4..0, the event ID bits 6..5 and the tip flag bit 7.
static std::vector<uint8_t> touch_report(const std::vector<Record> &records) {
  const uint16_t len = 7 + 10 * records.size();
  std::vector<uint8_t> report{uint8_t(len), uint8_t(len >> 8), 0x01, 0, 0, uint8_t(records.size()), 0};
  for (const auto &r : records) {
    const uint8_t touch_byte = 0x80 | (1 << 5) | r.touch_id;  // tip, event ID 1 (touch down), touch ID
    const uint8_t rec[10] = {
        0x00, touch_byte, uint8_t(r.x), uint8_t(r.x >> 8), uint8_t(r.y), uint8_t(r.y >> 8), 0x20, 0, 0, 0};
    report.insert(report.end(), rec, rec + sizeof(rec));
  }
  return report;
}

class TT21100TouchTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->hub_.set_i2c_bus(&this->bus_);
    this->hub_.set_i2c_address(0x24);
    this->hub_.set_interrupt_pin(nullptr);
    this->hub_.setup();
  }

  // A touch loop defers work on the hub; a fresh App drops it before the hub goes away
  void TearDown() override {
    App.~Application();
    new (&App) Application();
  }

  touchscreen::TouchPoints_t read_(const std::vector<Record> &records) {
    this->bus_.report = touch_report(records);
    this->hub_.update();
    this->hub_.loop();
    return this->hub_.get_touches();
  }

  TouchReportBus bus_;
  TT21100Touchscreen hub_;
};

TEST_F(TT21100TouchTest, SingleTouchUsesItsTouchId) {
  auto touches = this->read_({{5, 120, 340}});
  ASSERT_EQ(touches.size(), 1u);
  EXPECT_EQ(touches[0].id, 5);
  EXPECT_EQ(touches[0].x_raw, 120);
  EXPECT_EQ(touches[0].y_raw, 340);
}

TEST_F(TT21100TouchTest, TwoFingersStaySeparate) {
  auto touches = this->read_({{0, 100, 200}, {2, 300, 400}});
  ASSERT_EQ(touches.size(), 2u);
  std::sort(touches.begin(), touches.end(), [](const auto &a, const auto &b) { return a.id < b.id; });
  EXPECT_EQ(touches[0].id, 0);
  EXPECT_EQ(touches[0].x_raw, 100);
  EXPECT_EQ(touches[0].y_raw, 200);
  EXPECT_EQ(touches[1].id, 2);
  EXPECT_EQ(touches[1].x_raw, 300);
  EXPECT_EQ(touches[1].y_raw, 400);
}

}  // namespace esphome::tt21100::testing
