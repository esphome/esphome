#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/m5stack_8angle/light/m5stack_8angle_light.h"
#include "esphome/components/light/light_state.h"

namespace esphome::m5stack_8angle::testing {

class WriteRecordingBus final : public i2c::I2CBus {
 public:
  std::vector<std::vector<uint8_t>> writes;

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *write_buffer, size_t write_count, uint8_t *read_buffer,
                             size_t read_count) override {
    EXPECT_EQ(address, 0x43);
    EXPECT_EQ(read_count, 0);
    this->writes.emplace_back(write_buffer, write_buffer + write_count);
    return i2c::ERROR_OK;
  }
};

TEST(RGBChannelLight, WritesSelectedLedWithFullBrightness) {
  WriteRecordingBus bus;
  M5Stack8AngleComponent device;
  device.set_i2c_bus(&bus);
  device.set_i2c_address(0x43);

  M5Stack8AngleRGBChannelLightOutput output(2);
  output.set_parent(&device);
  light::LightState state(&output);
  state.current_values =
      light::LightColorValues(light::ColorMode::RGB, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);

  output.write_state(&state);

  ASSERT_EQ(bus.writes.size(), 1);
  EXPECT_EQ(bus.writes[0], (std::vector<uint8_t>{0x38, 255, 0, 0, 100}));
}

TEST(RGBChannelLight, WritesOffState) {
  WriteRecordingBus bus;
  M5Stack8AngleComponent device;
  device.set_i2c_bus(&bus);
  device.set_i2c_address(0x43);

  M5Stack8AngleRGBChannelLightOutput output(8);
  output.set_parent(&device);
  light::LightState state(&output);
  state.current_values =
      light::LightColorValues(light::ColorMode::RGB, 0.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);

  output.write_state(&state);

  ASSERT_EQ(bus.writes.size(), 1);
  EXPECT_EQ(bus.writes[0], (std::vector<uint8_t>{0x50, 0, 0, 0, 100}));
}

}  // namespace esphome::m5stack_8angle::testing
