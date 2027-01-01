#include <gtest/gtest.h>

#include <memory>
#include <ostream>
#include <utility>
#include <vector>

#include "esphome/components/tlc59208f/tlc59208f_output.h"

namespace esphome::tlc59208f::testing {

struct RegisterWrite {
  uint8_t reg;
  uint8_t value;
  bool operator==(const RegisterWrite &other) const { return this->reg == other.reg && this->value == other.value; }
};

void PrintTo(const RegisterWrite &w, std::ostream *os) {  // NOLINT(readability-identifier-naming): gtest hook
  *os << "{0x" << std::hex << int(w.reg) << ", 0x" << int(w.value) << "}";
}

// Records every register the driver writes, in order. The top bit of the register address asks the chip to
// auto-increment through the following registers.
class RecordingBus : public i2c::I2CBus {
 public:
  static constexpr uint8_t ADDRESS = 0x40;

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *write_buffer, size_t write_count, uint8_t *read_buffer,
                             size_t read_count) override {
    EXPECT_EQ(read_count, 0u);
    if (address != ADDRESS) {
      // The software reset call
      this->other_transfers.emplace_back(address, std::vector<uint8_t>(write_buffer, write_buffer + write_count));
      return i2c::ERROR_OK;
    }
    uint8_t reg = write_buffer[0] & 0x7F;
    const bool auto_increment = (write_buffer[0] & 0x80) != 0;
    if (reg == this->fail_register && this->failures > 0) {
      this->failures--;
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    for (size_t i = 1; i < write_count; i++) {
      this->writes.push_back({reg, write_buffer[i]});
      if (auto_increment)
        reg++;
    }
    return i2c::ERROR_OK;
  }

  std::vector<RegisterWrite> writes;
  std::vector<std::pair<uint8_t, std::vector<uint8_t>>> other_transfers;
  uint8_t fail_register{0xFF};
  unsigned failures{0};
};

struct Device {
  uint8_t channels;
  uint8_t mode1;
  uint8_t mode2;
  uint8_t reset_address;
};

// The values code generation passes for each device
static constexpr Device TLC59208F{8, 0x01, 0x08, 0x4B};
static constexpr Device PCA9635{16, 0x00, 0x04, 0};

std::unique_ptr<TLC59208FOutput> make_unset_output(const Device &device, RecordingBus &bus) {
  auto output = std::make_unique<TLC59208FOutput>(device.channels, device.mode1, device.mode2, device.reset_address);
  output->set_i2c_bus(&bus);
  output->set_i2c_address(RecordingBus::ADDRESS);
  return output;
}

std::unique_ptr<TLC59208FOutput> make_output(const Device &device, RecordingBus &bus) {
  auto output = make_unset_output(device, bus);
  output->setup();
  EXPECT_FALSE(output->is_failed());
  bus.writes.clear();
  return output;
}

struct SetupCase {
  const char *name;
  Device device;
  uint8_t first_ledout_register;
  std::vector<std::pair<uint8_t, std::vector<uint8_t>>> reset_transfers;
};

class SetupTest : public ::testing::TestWithParam<SetupCase> {};

// MODE1, MODE2, every PWM register cleared, then every channel handed to PWM through LEDOUT
TEST_P(SetupTest, SetupClearsPwmBeforeEnablingOutputs) {
  const auto &c = GetParam();
  RecordingBus bus;
  auto output = make_unset_output(c.device, bus);

  output->setup();

  std::vector<RegisterWrite> expected{{0x00, c.device.mode1}, {0x01, c.device.mode2}};
  for (uint8_t channel = 0; channel < c.device.channels; channel++)
    expected.push_back({static_cast<uint8_t>(0x02 + channel), 0});
  for (uint8_t i = 0; i < c.device.channels / 4; i++)
    expected.push_back({static_cast<uint8_t>(c.first_ledout_register + i), 0xAA});
  EXPECT_EQ(bus.writes, expected);
  EXPECT_EQ(bus.other_transfers, c.reset_transfers);
  EXPECT_FALSE(output->is_failed());
}

INSTANTIATE_TEST_SUITE_P(Devices, SetupTest,
                         ::testing::Values(SetupCase{"Pca9635", PCA9635, 0x14, {}},
                                           SetupCase{"Tlc59208f", TLC59208F, 0x0C, {{0x4B, {0xA5, 0x5A}}}}),
                         [](const ::testing::TestParamInfo<SetupCase> &info) { return info.param.name; });

class SetupFailureTest : public ::testing::TestWithParam<uint8_t> {};

// A failed transfer at any step of setup marks the component failed
TEST_P(SetupFailureTest, FailedTransferMarksFailed) {
  RecordingBus bus;
  auto output = make_unset_output(PCA9635, bus);
  bus.fail_register = GetParam();
  bus.failures = 1;

  output->setup();

  EXPECT_TRUE(output->is_failed());
}

// MODE1, MODE2, the PWM block and the LEDOUT block
INSTANTIATE_TEST_SUITE_P(Steps, SetupFailureTest, ::testing::Values(0x00, 0x01, 0x02, 0x14));

struct FullOnCase {
  const char *name;
  Device device;
  uint8_t channel;
  uint8_t ledout_register;
  uint8_t ledout_value;
};

class FullOnTest : public ::testing::TestWithParam<FullOnCase> {};

// 100% switches the channel's LDR bits to fully on (01) and leaves its neighbours on PWM (10). The PWM register
// is not written, since LEDOUT overrides it.
TEST_P(FullOnTest, FullOnWritesOnlyTheLedoutRegister) {
  const auto &c = GetParam();
  RecordingBus bus;
  auto output = make_output(c.device, bus);

  output->write_channel(c.channel, 1.0f);
  output->loop();

  EXPECT_EQ(bus.writes, (std::vector<RegisterWrite>{{c.ledout_register, c.ledout_value}}));
  EXPECT_FALSE(output->status_has_warning());
}

INSTANTIATE_TEST_SUITE_P(Devices, FullOnTest,
                         ::testing::Values(
                             // LEDOUT0 follows 16 PWM registers and GRPPWM, GRPFREQ: 0x14 to 0x17
                             FullOnCase{"Pca9635Channel15", PCA9635, 15, 0x17, 0x6A},
                             FullOnCase{"Pca9635Channel0", PCA9635, 0, 0x14, 0xA9},
                             FullOnCase{"Pca9635Channel6", PCA9635, 6, 0x15, 0x9A},
                             // LEDOUT0 follows 8 PWM registers and GRPPWM, GRPFREQ: 0x0C and 0x0D
                             FullOnCase{"Tlc59208fChannel7", TLC59208F, 7, 0x0D, 0x6A},
                             FullOnCase{"Tlc59208fChannel1", TLC59208F, 1, 0x0C, 0xA6}),
                         [](const ::testing::TestParamInfo<FullOnCase> &info) { return info.param.name; });

// A second channel at 100% in the same LEDOUT register keeps the first one fully on.
TEST(TLC59208FTest, NeighbourAtFullOnStaysOn) {
  RecordingBus bus;
  auto output = make_output(PCA9635, bus);

  output->write_channel(12, 1.0f);
  output->write_channel(15, 1.0f);
  output->loop();

  EXPECT_EQ(bus.writes, (std::vector<RegisterWrite>{{0x17, 0xA9}, {0x17, 0x69}}));
}

// Leaving 100% sets the PWM value before LEDOUT hands the channel back to PWM, so it never drops to an old value.
TEST(TLC59208FTest, LeavingFullOnWritesPwmThenLedout) {
  RecordingBus bus;
  auto output = make_output(PCA9635, bus);
  output->write_channel(15, 1.0f);
  output->loop();
  bus.writes.clear();

  output->write_channel(15, 0.5f);
  output->loop();

  EXPECT_EQ(bus.writes, (std::vector<RegisterWrite>{{0x02 + 15, 128}, {0x17, 0xAA}}));
}

// A failed LEDOUT write leaves the channel pending with a warning, and the next loop writes it again.
TEST(TLC59208FTest, FailedLedoutWriteIsRetried) {
  RecordingBus bus;
  auto output = make_output(PCA9635, bus);
  bus.fail_register = 0x17;
  bus.failures = 1;

  output->write_channel(15, 1.0f);
  output->loop();
  EXPECT_TRUE(bus.writes.empty());
  EXPECT_TRUE(output->status_has_warning());

  output->loop();
  EXPECT_EQ(bus.writes, (std::vector<RegisterWrite>{{0x17, 0x6A}}));
  EXPECT_FALSE(output->status_has_warning());
}

}  // namespace esphome::tlc59208f::testing
