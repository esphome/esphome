#include <gtest/gtest.h>

#include <array>

#include "esphome/components/m5stack_8angle/m5stack_8angle.h"

namespace esphome::m5stack_8angle::testing {

class StopRequiredBus final : public i2c::I2CBus {
 public:
  std::array<uint8_t, 256> data{};
  uint8_t selected{0};
  bool combined_read{false};
  size_t writes{0};
  size_t reads{0};

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *write_buffer, size_t write_count, uint8_t *read_buffer,
                             size_t read_count) override {
    EXPECT_EQ(address, 0x43);

    if (write_count != 0 && read_count != 0) {
      // Combined register-write/read transactions are not supported by the Unit.
      this->combined_read = true;
      return i2c::ERROR_TIMEOUT;
    }
    if (write_count != 0) {
      this->selected = write_buffer[0];
      this->writes++;
      return i2c::ERROR_OK;
    }
    if (read_count != 0) {
      this->reads++;
      for (size_t i = 0; i < read_count; i++)
        read_buffer[i] = this->data[this->selected + i];
      return i2c::ERROR_OK;
    }
    return i2c::ERROR_OK;
  }
};

TEST(ReadProtocol, UsesStopThenSeparateStart) {
  StopRequiredBus bus;
  M5Stack8AngleComponent device;
  device.set_i2c_bus(&bus);
  device.set_i2c_address(0x43);

  bus.data[0x06] = 0x34;
  bus.data[0x07] = 0x12;
  EXPECT_EQ(device.read_knob_pos_raw(3, AnalogBits::BITS_12), 0x1234);

  bus.data[0x20] = 1;
  EXPECT_EQ(device.read_switch(), 1);

  EXPECT_FALSE(bus.combined_read);
  EXPECT_EQ(bus.writes, 2U);
  EXPECT_EQ(bus.reads, 2U);
}

TEST(ReadProtocol, SetupUsesStopThenSeparateStart) {
  StopRequiredBus bus;
  bus.data[0xFE] = 1;
  M5Stack8AngleComponent device;
  device.set_i2c_bus(&bus);
  device.set_i2c_address(0x43);

  device.setup();

  EXPECT_FALSE(bus.combined_read);
  EXPECT_FALSE(device.is_failed());
}

}  // namespace esphome::m5stack_8angle::testing
