#include <gtest/gtest.h>

#include "esphome/components/tca9548a/tca9548a.h"

namespace esphome::tca9548a::testing {

static constexpr uint8_t MUX_ADDRESS = 0x70;
static constexpr uint8_t DEVICE_ADDRESS = 0x5A;
static constexpr uint32_t PORT_FREQUENCY = 400000;

// Upstream bus whose next deselects, device transfers and frequency switches can be made to fail
class FlakyBus final : public i2c::I2CBus {
 public:
  int deselect_failures{0};
  int device_failures{0};
  int failing_switch{0};  // 1-based number of the frequency switch to fail, 0 for none

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *write_buffer, size_t write_count, uint8_t *read_buffer,
                             size_t read_count) override {
    const bool deselect = address == MUX_ADDRESS && write_count == 1 && write_buffer[0] == 0;
    if (deselect)
      return fail_next(this->deselect_failures, i2c::ERROR_NOT_ACKNOWLEDGED);
    if (address == DEVICE_ADDRESS)
      return fail_next(this->device_failures, i2c::ERROR_NOT_ACKNOWLEDGED);
    return i2c::ERROR_OK;
  }
  i2c::ErrorCode switch_frequency(uint32_t frequency) override {
    if (++this->switches == this->failing_switch)
      return i2c::ERROR_UNKNOWN;
    this->frequency = frequency;
    return i2c::ERROR_OK;
  }
  uint32_t get_frequency() const override { return this->frequency; }
  uint32_t frequency{100000};
  int switches{0};

 private:
  static i2c::ErrorCode fail_next(int &failures, i2c::ErrorCode err) {
    if (failures == 0)
      return i2c::ERROR_OK;
    failures--;
    return err;
  }
};

// Run with and without a port frequency, which take different paths
class TCA9548AStatusTest : public ::testing::TestWithParam<uint32_t> {
 protected:
  void SetUp() override {
    this->mux_.set_i2c_bus(&this->bus_);
    this->mux_.set_i2c_address(MUX_ADDRESS);
    this->channel_.set_parent(&this->mux_);
    this->channel_.set_channel(3);
    this->channel_.set_frequency(GetParam());
    this->device_.set_i2c_bus(&this->channel_);
    this->device_.set_i2c_address(DEVICE_ADDRESS);
  }

  i2c::ErrorCode write_() {
    static constexpr uint8_t VALUE = 7;
    return this->device_.write(&VALUE, 1);
  }

  FlakyBus bus_;
  TCA9548AComponent mux_;
  TCA9548AChannel channel_;
  i2c::I2CDevice device_;
};

TEST_P(TCA9548AStatusTest, FailedDeselectClearsOnTheNextGoodTransfer) {
  this->bus_.deselect_failures = 1;
  EXPECT_EQ(this->write_(), i2c::ERROR_OK);
  EXPECT_TRUE(this->mux_.status_has_error());

  EXPECT_EQ(this->write_(), i2c::ERROR_OK);
  EXPECT_FALSE(this->mux_.status_has_error());
}

// The multiplexer answered, so a device that does not is no reason to keep its error
TEST_P(TCA9548AStatusTest, DeviceNackStillClearsTheMultiplexerError) {
  this->bus_.deselect_failures = 1;
  EXPECT_EQ(this->write_(), i2c::ERROR_OK);
  EXPECT_TRUE(this->mux_.status_has_error());

  this->bus_.device_failures = 1;
  EXPECT_EQ(this->write_(), i2c::ERROR_NOT_ACKNOWLEDGED);
  EXPECT_FALSE(this->mux_.status_has_error());
}

INSTANTIATE_TEST_SUITE_P(PortFrequency, TCA9548AStatusTest, ::testing::Values(0u, PORT_FREQUENCY));

// Switches on a port at 400 kHz behind a 100 kHz bus: to the select frequency, to the port's, back to the select
// frequency, back to the original one
static constexpr int SWITCH_BACK_TO_SELECT = 3;

struct SwitchFailureCase {
  int device_failures;
  i2c::ErrorCode expected;
};

// A failed switch back sets the error and the transfer does not clear it, whatever the device answered; the device's
// own error is still the one returned
TEST(TCA9548ASwitchStatusTest, FailedSwitchBackKeepsTheErrorUntilTheNextGoodTransfer) {
  for (const SwitchFailureCase &c :
       {SwitchFailureCase{0, i2c::ERROR_UNKNOWN}, SwitchFailureCase{1, i2c::ERROR_NOT_ACKNOWLEDGED}}) {
    SCOPED_TRACE(c.device_failures);
    FlakyBus bus;
    TCA9548AComponent mux;
    TCA9548AChannel channel;
    i2c::I2CDevice device;
    mux.set_i2c_bus(&bus);
    mux.set_i2c_address(MUX_ADDRESS);
    channel.set_parent(&mux);
    channel.set_channel(3);
    channel.set_frequency(PORT_FREQUENCY);
    device.set_i2c_bus(&channel);
    device.set_i2c_address(DEVICE_ADDRESS);
    const uint8_t value = 7;

    bus.failing_switch = SWITCH_BACK_TO_SELECT;
    bus.device_failures = c.device_failures;
    EXPECT_EQ(device.write(&value, 1), c.expected);
    EXPECT_TRUE(mux.status_has_error());

    EXPECT_EQ(device.write(&value, 1), i2c::ERROR_OK);
    EXPECT_FALSE(mux.status_has_error());
  }
}

}  // namespace esphome::tca9548a::testing
