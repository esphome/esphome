#include <gtest/gtest.h>

#include <tuple>
#include "esphome/components/tca9548a/tca9548a.h"

namespace esphome::tca9548a::testing {

static constexpr uint8_t MUX_ADDRESS = 0x70;
static constexpr uint8_t DEVICE_ADDRESS = 0x5A;
static constexpr uint32_t PORT_FREQUENCY = 400000;
// Switches on a port at 400 kHz behind a 100 kHz bus: to the select frequency, to the port's, back to the select
// frequency, back to the original one
static constexpr int SWITCH_BACK_TO_SELECT = 3;

// Upstream bus whose next deselects and device transfers, or one numbered frequency switch, can be made to fail
class FlakyBus final : public i2c::I2CBus {
 public:
  int deselect_failures{0};
  int device_failures{0};
  int failing_switch{0};  // 1-based number of the frequency switch to fail, 0 for none

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *write_buffer, size_t write_count, uint8_t *read_buffer,
                             size_t read_count) override {
    const bool deselect = address == MUX_ADDRESS && write_count == 1 && write_buffer[0] == 0;
    if (deselect)
      return fail_next(this->deselect_failures);
    if (address == DEVICE_ADDRESS)
      return fail_next(this->device_failures);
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
  static i2c::ErrorCode fail_next(int &failures) {
    if (failures == 0)
      return i2c::ERROR_OK;
    failures--;
    return i2c::ERROR_NOT_ACKNOWLEDGED;
  }
};

// A device that answers or not, and the result the write returns
struct DeviceCase {
  int device_failures;
  i2c::ErrorCode expected;
};

static constexpr DeviceCase DEVICE_ANSWERS{0, i2c::ERROR_OK};
static constexpr DeviceCase DEVICE_NACKS{1, i2c::ERROR_NOT_ACKNOWLEDGED};

class TCA9548ATestBase : public ::testing::Test {
 protected:
  void attach_(uint32_t port_frequency) {
    this->mux_.set_i2c_bus(&this->bus_);
    this->mux_.set_i2c_address(MUX_ADDRESS);
    this->channel_.set_parent(&this->mux_);
    this->channel_.set_channel(3);
    this->channel_.set_frequency(port_frequency);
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

// With and without a port frequency, which take different paths. The multiplexer answered, so an earlier error is
// over, whatever the device answered
class TCA9548AStatusTest : public TCA9548ATestBase,
                           public ::testing::WithParamInterface<std::tuple<uint32_t, DeviceCase>> {
 protected:
  void SetUp() override { this->attach_(std::get<0>(GetParam())); }
};

TEST_P(TCA9548AStatusTest, FailedDeselectClearsOnTheNextTransferTheMultiplexerAnswers) {
  const DeviceCase &device = std::get<1>(GetParam());
  this->bus_.deselect_failures = 1;
  EXPECT_EQ(this->write_(), i2c::ERROR_OK);
  EXPECT_TRUE(this->mux_.status_has_error());

  this->bus_.device_failures = device.device_failures;
  EXPECT_EQ(this->write_(), device.expected);
  EXPECT_FALSE(this->mux_.status_has_error());
}

INSTANTIATE_TEST_SUITE_P(PortFrequency, TCA9548AStatusTest,
                         ::testing::Combine(::testing::Values(0u, PORT_FREQUENCY),
                                            ::testing::Values(DEVICE_ANSWERS, DEVICE_NACKS)));

// A failed switch back sets the error and the transfer does not clear it, whatever the device answered; the device's
// own error is still the one returned
class TCA9548ASwitchStatusTest : public TCA9548ATestBase, public ::testing::WithParamInterface<DeviceCase> {
 protected:
  void SetUp() override { this->attach_(PORT_FREQUENCY); }
};

TEST_P(TCA9548ASwitchStatusTest, FailedSwitchBackKeepsTheErrorUntilTheNextGoodTransfer) {
  this->bus_.failing_switch = SWITCH_BACK_TO_SELECT;
  this->bus_.device_failures = GetParam().device_failures;
  EXPECT_EQ(this->write_(), GetParam().expected);
  EXPECT_TRUE(this->mux_.status_has_error());

  EXPECT_EQ(this->write_(), i2c::ERROR_OK);
  EXPECT_FALSE(this->mux_.status_has_error());
}

INSTANTIATE_TEST_SUITE_P(Device, TCA9548ASwitchStatusTest,
                         ::testing::Values(DeviceCase{0, i2c::ERROR_UNKNOWN}, DEVICE_NACKS));

}  // namespace esphome::tca9548a::testing
