#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/usb_uvc/control_values.h"

namespace esphome::usb_uvc::testing {

static void append(std::vector<uint8_t> &data, std::initializer_list<uint8_t> desc) { data.insert(data.end(), desc); }

static void append_camera(std::vector<uint8_t> &data, uint8_t terminal, uint8_t unit) {
  append(data, {9, 0x04, 0, 0, 0, 0x0E, 0x01, 0, 0});               // video control interface
  append(data, {8, 0x24, 0x02, 0x33, 0x01, 0x01, 0, 0});            // input terminal that is not a camera
  append(data, {8, 0x24, 0x02, terminal, 0x01, 0x02, 0, 0});        // camera terminal
  append(data, {11, 0x24, 0x05, unit, 1, 0, 0, 2, 0x5B, 0x17, 0});  // processing unit
  append(data, {9, 0x04, 1, 0, 0, 0x0E, 0x02, 0, 0});               // video streaming interface
  append(data, {8, 0x24, 0x05, 0x44, 0, 0, 0, 0});                  // looks like a unit, but is a frame size
}

TEST(UsbUvcControls, FindsTheUnitsOfEachCamera) {
  std::vector<uint8_t> data{9, 0x02, 0, 0, 4, 1, 0, 0x80, 50};
  append_camera(data, 1, 2);
  append_camera(data, 5, 6);
  struct Expected {
    uint8_t index;
    uint8_t camera_terminal;
    uint8_t processing_unit;
  };
  // The third camera is not in the descriptor
  static constexpr Expected EXPECTED[] = {{0, 1, 2}, {1, 5, 6}, {2, 0, 0}};
  for (const auto &e : EXPECTED) {
    SCOPED_TRACE(e.index);
    const auto units = find_control_units(data.data(), data.size(), e.index);
    EXPECT_EQ(units.camera_terminal, e.camera_terminal);
    EXPECT_EQ(units.processing_unit, e.processing_unit);
  }
}

TEST(UsbUvcControls, StopsAtABrokenDescriptor) {
  std::vector<uint8_t> whole;
  append_camera(whole, 1, 2);
  // Cut off inside the processing unit; a copy of its own, so that reading past the end is noticed
  const std::vector<uint8_t> cut(whole.begin(), whole.begin() + 9 + 8 + 8 + 4);
  EXPECT_EQ(find_control_units(cut.data(), cut.size(), 0).processing_unit, 0);
  whole[9] = 0;
  EXPECT_EQ(find_control_units(whole.data(), whole.size(), 0).camera_terminal, 0);
}

TEST(UsbUvcControls, DecodesValues) {
  const uint8_t data[] = {0xF0, 0xFF, 0x01, 0x00};
  EXPECT_EQ(decode_control(data, true), -16);
  EXPECT_EQ(decode_control(data, false), 0x1FFF0);
  const uint8_t one_byte[] = {0xF0, 0, 0, 0};
  EXPECT_EQ(decode_control(one_byte, false), 0xF0);
}

struct RawCase {
  float value;
  ValueType type;
  ControlRange range;
  int32_t raw;
  float back;
};

class UsbUvcControlValue : public ::testing::TestWithParam<RawCase> {};

TEST_P(UsbUvcControlValue, IsConverted) {
  const auto &c = GetParam();
  EXPECT_EQ(control_to_raw(c.value, c.type, c.range), c.raw);
  EXPECT_FLOAT_EQ(control_from_raw(c.raw, c.type, c.range), c.back);
}

static constexpr auto PERCENT = ValueType::VALUE_TYPE_PERCENT;
static constexpr auto EXPOSURE_MODE = ValueType::VALUE_TYPE_EXPOSURE_MODE;

INSTANTIATE_TEST_SUITE_P(
    UsbUvc, UsbUvcControlValue,
    ::testing::Values(RawCase{0, PERCENT, {0, 255, 1}, 0, 0}, RawCase{100, PERCENT, {0, 255, 1}, 255, 100},
                      RawCase{50, PERCENT, {-64, 64, 1}, 0, 50}, RawCase{0, PERCENT, {-64, 64, 1}, -64, 0},
                      // The nearest step, and never above the maximum
                      RawCase{99, PERCENT, {0, 100, 10}, 100, 100}, RawCase{94, PERCENT, {0, 100, 10}, 90, 90},
                      RawCase{100, PERCENT, {0, 95, 10}, 90, 95}, RawCase{34, PERCENT, {0, 3, 1}, 1, 33},
                      // 2.54 is nearer to 2 than to 4, though it rounds to 3 on its own
                      RawCase{1, PERCENT, {0, 254, 2}, 2, 1},
                      // A camera that reports no step
                      RawCase{50, PERCENT, {0, 200, 0}, 100, 50},
                      RawCase{5, ValueType::VALUE_TYPE_MILLISECONDS, {1, 10000, 1}, 50, 5},
                      RawCase{0.1f, ValueType::VALUE_TYPE_MILLISECONDS, {3, 2047, 1}, 3, 0.3f},
                      RawCase{10000, ValueType::VALUE_TYPE_KELVIN, {2800, 6500, 1}, 6500, 6500},
                      RawCase{2, ValueType::VALUE_TYPE_INDEX, {}, 2, 2},
                      RawCase{1, EXPOSURE_MODE, {0, 0, EXPOSURE_MODE_MANUAL | EXPOSURE_MODE_AUTO}, 2, 1},
                      RawCase{1, EXPOSURE_MODE, {0, 0, EXPOSURE_MODE_MANUAL | EXPOSURE_MODE_APERTURE_PRIORITY}, 8, 1},
                      RawCase{0, EXPOSURE_MODE, {0, 0, EXPOSURE_MODE_MANUAL | EXPOSURE_MODE_AUTO}, 1, 0},
                      RawCase{0, EXPOSURE_MODE, {0, 0, EXPOSURE_MODE_SHUTTER_PRIORITY | EXPOSURE_MODE_AUTO}, 4, 0}));

}  // namespace esphome::usb_uvc::testing
