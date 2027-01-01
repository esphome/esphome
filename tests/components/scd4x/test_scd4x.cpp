#ifdef USE_HOST

#include <gtest/gtest.h>
#include <algorithm>
#include <vector>

#include "esphome/components/scd4x/scd4x.h"
#include "esphome/components/logger/logger.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::scd4x::testing {

class SCD4XBus final : public i2c::I2CBus {
 public:
  uint16_t ready_status{0x8000};
  uint16_t sensor_variant{0x1440};
  bool fail_variant_read{false};
  uint16_t serial_number[3]{0x000a, 0x01bc, 0x00ef};
  uint16_t command{0};
  uint32_t command_ms{0};
  bool early_read{false};
  uint16_t calibration_result{500};
  bool corrupt_calibration_crc{false};
  bool fail_restart{false};
  bool fail_reset{false};
  bool fail_stop{false};
  bool fail_status{false};
  bool corrupt_status_crc{false};
  uint32_t calibration_read_ms{0};
  std::vector<uint16_t> commands;
  std::vector<uint32_t> command_times;

  uint16_t last_command() const {
    EXPECT_FALSE(this->commands.empty());
    return this->commands.empty() ? 0 : this->commands.back();
  }

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, 0x62);
    if (size >= 2) {
      this->command = (data[0] << 8) | data[1];
      this->command_ms = millis();
      this->commands.push_back(this->command);
      this->command_times.push_back(this->command_ms);
      if (this->fail_restart && this->command == 0x21b1)
        return i2c::ERROR_NOT_ACKNOWLEDGED;
      if (this->fail_reset && this->command == 0x3632)
        return i2c::ERROR_NOT_ACKNOWLEDGED;
      if (this->fail_stop && this->command == 0x3f86)
        return i2c::ERROR_NOT_ACKNOWLEDGED;
      if (this->fail_status && this->command == 0xe4b8)
        return i2c::ERROR_NOT_ACKNOWLEDGED;
      return i2c::ERROR_OK;
    }
    if (this->fail_variant_read && this->command == 0x202f)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    if (millis() - this->command_ms < 1)
      this->early_read = true;
    for (size_t i = 0; i < out_size; i += 3) {
      uint16_t word = this->command == 0xe4b8 ? this->ready_status : 500;
      if (this->command == 0x202f)
        word = this->sensor_variant;
      if (this->command == 0x3682)
        word = this->serial_number[i / 3];
      if (this->command == 0x362f) {
        this->calibration_read_ms = millis();
        word = this->calibration_result;
      }
      out[i] = word >> 8;
      out[i + 1] = word;
      out[i + 2] = crc8(out + i, 2, 0xFF, 0x31, true);
      if ((this->command == 0x362f && this->corrupt_calibration_crc) ||
          (this->command == 0xe4b8 && this->corrupt_status_crc))
        out[i + 2] ^= 1;
    }
    return i2c::ERROR_OK;
  }
};

class SCD4XTest : public ::testing::Test {
 protected:
  SCD4XBus bus_;
  SCD4XComponent component_;
  sensor::Sensor co2_;

  void SetUp() override {
    this->component_.set_i2c_bus(&this->bus_);
    this->component_.set_i2c_address(0x62);
    this->component_.set_co2_sensor(&this->co2_);
    this->component_.set_temperature_offset(4.0f);
    this->component_.setup();
    this->advance_(1001);
    this->advance_(501);
    this->bus_.commands.clear();
    this->bus_.command_times.clear();
  }

  void advance_(uint32_t ms) {
    delay(ms);  // NOLINT
    App.scheduler.call(millis());
  }

  void TearDown() override {
    this->component_.mark_failed();
    this->advance_(31000);
  }
};

TEST(SCD4XStartupTest, LogsFullSerialNumberWithLeadingZeros) {
  SCD4XBus bus;
  SCD4XComponent component;
  component.set_i2c_bus(&bus);
  component.set_i2c_address(0x62);
  component.set_temperature_offset(4.0f);
  const auto baud_rate = logger::global_logger->get_baud_rate();
  logger::global_logger->set_baud_rate(115200);
  ::testing::internal::CaptureStdout();
  component.setup();
  delay(1001);  // NOLINT
  App.scheduler.call(millis());
  delay(501);  // NOLINT
  App.scheduler.call(millis());
  const std::string log = ::testing::internal::GetCapturedStdout();
  logger::global_logger->set_baud_rate(baud_rate);
  EXPECT_NE(log.find("Serial number 000a01bc00ef"), std::string::npos) << log;
  component.mark_failed();
}

static void run_startup(SCD4XComponent &component) {
  component.setup();
  delay(1001);  // NOLINT
  App.scheduler.call(millis());
  delay(501);  // NOLINT
  App.scheduler.call(millis());
}

TEST(SCD4XStartupTest, ValidatesMeasurementModesForEachVariant) {
  const struct {
    uint16_t variant;
    bool single_shot;
  } variants[] = {{0x0abc, false}, {0x1abc, true}, {0x5abc, true}};
  const std::pair<MeasurementMode, uint16_t> modes[] = {
      {PERIODIC, 0x21b1},
      {LOW_POWER_PERIODIC, 0x21ac},
      {SINGLE_SHOT, 0x219d},
      {SINGLE_SHOT_RHT_ONLY, 0x2196},
  };
  for (const auto &variant : variants) {
    for (const auto &[mode, command] : modes) {
      SCOPED_TRACE(::testing::Message() << "variant=" << variant.variant << " mode=" << int(mode));
      SCD4XBus bus;
      bus.sensor_variant = variant.variant;
      SCD4XComponent component;
      component.set_i2c_bus(&bus);
      component.set_i2c_address(0x62);
      component.set_temperature_offset(4.0f);
      component.set_measurement_mode(mode);
      run_startup(component);
      const bool supported = mode == PERIODIC || mode == LOW_POWER_PERIODIC || variant.single_shot;
      EXPECT_EQ(component.is_failed(), !supported);
      EXPECT_NE(std::find(bus.commands.begin(), bus.commands.end(), 0x202f), bus.commands.end());
      EXPECT_EQ(std::find(bus.commands.begin(), bus.commands.end(), command) != bus.commands.end(), supported);
      component.mark_failed();
    }
  }
}

TEST(SCD4XStartupTest, RejectsFailedVariantIdentification) {
  SCD4XBus bus;
  bus.fail_variant_read = true;
  SCD4XComponent component;
  component.set_i2c_bus(&bus);
  component.set_i2c_address(0x62);
  component.set_temperature_offset(4.0f);
  run_startup(component);
  EXPECT_TRUE(component.is_failed());
  EXPECT_EQ(bus.commands, (std::vector<uint16_t>{0x3f86, 0x3682, 0x202f}));
}

TEST(SCD4XStartupTest, RejectsUnknownVariant) {
  SCD4XBus bus;
  bus.sensor_variant = 0x2345;
  SCD4XComponent component;
  component.set_i2c_bus(&bus);
  component.set_i2c_address(0x62);
  component.set_temperature_offset(4.0f);
  run_startup(component);
  EXPECT_TRUE(component.is_failed());
  EXPECT_EQ(bus.commands, (std::vector<uint16_t>{0x3f86, 0x3682, 0x202f}));
}

TEST(SCD4XStartupTest, WaitsBetweenSettingsAndStart) {
  for (bool use_target : {false, true}) {
    for (bool use_pressure : {false, true}) {
      SCD4XBus bus;
      SCD4XComponent component;
      component.set_i2c_bus(&bus);
      component.set_i2c_address(0x62);
      component.set_temperature_offset(4.0f);
      component.set_automatic_self_calibration(true);
      if (use_target)
        component.set_automatic_self_calibration_target(420);
      if (use_pressure)
        component.set_ambient_pressure_compensation(1000);

      component.setup();
      delay(1001);  // NOLINT
      App.scheduler.call(millis());
      delay(501);  // NOLINT
      App.scheduler.call(millis());

      std::vector<uint16_t> expected = {
          0x3f86, 0x3682, 0x202f, 0x241d, static_cast<uint16_t>(use_pressure ? 0xe000 : 0x2427), 0x2416};
      if (use_target)
        expected.push_back(0x243a);
      expected.push_back(0x21b1);
      EXPECT_EQ(bus.commands, expected);
      if (bus.commands == expected) {
        // The serial number read already waits 1 ms. Check every settings write through start.
        for (size_t i = 3; i + 1 < bus.command_times.size(); i++)
          EXPECT_GE(bus.command_times[i + 1] - bus.command_times[i], 1u);
      }
      component.mark_failed();
    }
  }
}

TEST_F(SCD4XTest, ReadsForcedCalibrationResultBeforeRestarting) {
  ASSERT_TRUE(this->component_.perform_forced_calibration(500));
  this->advance_(501);
  ASSERT_EQ(this->bus_.commands, (std::vector<uint16_t>{0x3f86, 0x362f, 0x21b1}));
  ASSERT_NE(this->bus_.calibration_read_ms, 0u);
  EXPECT_GE(this->bus_.calibration_read_ms - this->bus_.command_times[1], 400u);
  EXPECT_LE(this->bus_.calibration_read_ms, this->bus_.command_times[2]);
  EXPECT_FALSE(this->component_.status_has_warning());
}

TEST_F(SCD4XTest, FactoryResetWaitsBeforeResumingConfiguredMode) {
  this->component_.set_measurement_mode(LOW_POWER_PERIODIC);
  this->component_.update();
  ASSERT_TRUE(this->component_.factory_reset());
  this->advance_(501);
  ASSERT_EQ(this->bus_.commands, (std::vector<uint16_t>{0x3f86, 0x3632}));
  this->component_.update();
  this->component_.set_ambient_pressure_compensation(1000);
  EXPECT_FALSE(this->component_.perform_forced_calibration(500));
  this->advance_(1190);
  EXPECT_EQ(this->bus_.commands.size(), 2u);
  this->advance_(20);
  ASSERT_EQ(this->bus_.commands, (std::vector<uint16_t>{0x3f86, 0x3632, 0x21ac}));
  EXPECT_GE(this->bus_.command_times[2] - this->bus_.command_times[1], 1200u);
  EXPECT_FALSE(this->component_.status_has_warning());
}

TEST_F(SCD4XTest, FactoryResetDoesNotOverlapForcedCalibration) {
  ASSERT_TRUE(this->component_.perform_forced_calibration(500));
  this->advance_(100);
  EXPECT_FALSE(this->component_.factory_reset());
  this->advance_(401);
  EXPECT_EQ(this->bus_.commands, (std::vector<uint16_t>{0x3f86, 0x362f, 0x21b1}));
}

TEST_F(SCD4XTest, FactoryResetReportsCommandFailures) {
  struct FailureCase {
    bool fail_reset;
    bool fail_restart;
    uint16_t last_command;
  };
  const FailureCase cases[] = {{true, false, 0x3632}, {false, true, 0x21b1}};
  for (const auto &test : cases) {
    this->bus_.fail_reset = test.fail_reset;
    this->bus_.fail_restart = test.fail_restart;
    this->component_.status_clear_warning();
    ASSERT_TRUE(this->component_.factory_reset());
    this->advance_(501);
    this->advance_(1201);
    EXPECT_EQ(this->bus_.last_command(), test.last_command);
    EXPECT_TRUE(this->component_.status_has_warning());
  }
}

TEST_F(SCD4XTest, FactoryResetResumesEachMeasurementMode) {
  const std::pair<MeasurementMode, uint16_t> modes[] = {
      {PERIODIC, 0x21b1},
      {LOW_POWER_PERIODIC, 0x21ac},
      {SINGLE_SHOT, 0x219d},
      {SINGLE_SHOT_RHT_ONLY, 0x2196},
  };
  for (const auto &[mode, command] : modes) {
    this->bus_.commands.clear();
    this->component_.set_measurement_mode(mode);
    ASSERT_TRUE(this->component_.factory_reset());
    this->advance_(501);
    this->advance_(1201);
    EXPECT_EQ(this->bus_.commands, (std::vector<uint16_t>{0x3f86, 0x3632, command}));
  }
}

TEST_F(SCD4XTest, FactoryResetReportsStopFailure) {
  this->bus_.fail_stop = true;
  EXPECT_FALSE(this->component_.factory_reset());
  this->advance_(1701);
  EXPECT_EQ(this->bus_.commands, (std::vector<uint16_t>{0x3f86}));
  EXPECT_TRUE(this->component_.status_has_warning());
}

TEST_F(SCD4XTest, ReportsFailedForcedCalibrationAfterRestart) {
  this->bus_.calibration_result = 0xFFFF;
  ASSERT_TRUE(this->component_.perform_forced_calibration(500));
  this->advance_(501);
  EXPECT_EQ(this->bus_.last_command(), 0x21b1);
  EXPECT_TRUE(this->component_.status_has_warning());
}

TEST_F(SCD4XTest, ReportsInvalidForcedCalibrationCRCAfterRestart) {
  this->bus_.corrupt_calibration_crc = true;
  ASSERT_TRUE(this->component_.perform_forced_calibration(500));
  this->advance_(501);
  EXPECT_EQ(this->bus_.last_command(), 0x21b1);
  EXPECT_TRUE(this->component_.status_has_warning());
}

TEST_F(SCD4XTest, ReportsRestartFailureAfterValidForcedCalibration) {
  this->bus_.fail_restart = true;
  ASSERT_TRUE(this->component_.perform_forced_calibration(500));
  this->advance_(501);
  EXPECT_NE(this->bus_.calibration_read_ms, 0u);
  EXPECT_EQ(this->bus_.last_command(), 0x21b1);
  EXPECT_TRUE(this->component_.status_has_warning());
}

TEST_F(SCD4XTest, RejectsStatusWithOnlyUpperBitsSet) {
  this->component_.update();
  this->advance_(1);
  EXPECT_FALSE(this->co2_.has_state());
  EXPECT_EQ(this->bus_.last_command(), 0xe4b8);
}

TEST_F(SCD4XTest, WaitsBeforeReadingStatusAndMeasurement) {
  this->bus_.ready_status = 1;
  this->component_.update();
  this->advance_(1);
  EXPECT_FALSE(this->bus_.early_read);
  EXPECT_TRUE(this->co2_.has_state());
}

TEST_F(SCD4XTest, EarlyNotReadyPollsDoNotRestartBeforeTheNextSample) {
  this->component_.set_measurement_mode(LOW_POWER_PERIODIC);
  for (int i = 0; i < 3; i++) {
    this->advance_(5000);
    this->component_.update();
    this->advance_(1);
  }
  EXPECT_EQ(this->bus_.last_command(), 0xe4b8);
  EXPECT_FALSE(this->component_.status_has_warning());

  this->bus_.ready_status = 1;
  this->component_.update();
  this->advance_(1);
  ASSERT_TRUE(this->co2_.has_state());
  this->bus_.ready_status = 0;
  for (int i = 0; i < 3; i++) {
    this->advance_(5000);
    this->component_.update();
    this->advance_(1);
  }
  EXPECT_EQ(this->bus_.last_command(), 0xe4b8);
  EXPECT_FALSE(this->component_.status_has_warning());
}

TEST_F(SCD4XTest, BusAndCRCFailuresStillCountBeforeSampleIsDue) {
  this->bus_.fail_status = true;
  this->component_.update();
  this->advance_(1);
  EXPECT_TRUE(this->component_.status_has_warning());
  this->bus_.fail_status = false;
  this->bus_.corrupt_status_crc = true;
  for (int i = 0; i < 2; i++) {
    this->component_.update();
    this->advance_(1);
  }
  EXPECT_EQ(this->bus_.last_command(), 0x3f86);
  this->advance_(501);
  EXPECT_EQ(this->bus_.last_command(), 0x21b1);
}

TEST_F(SCD4XTest, CalibrationRestartsTheSampleWait) {
  this->bus_.ready_status = 1;
  this->component_.update();
  this->advance_(1);
  ASSERT_TRUE(this->co2_.has_state());
  ASSERT_TRUE(this->component_.perform_forced_calibration(500));
  this->advance_(501);
  this->bus_.ready_status = 0;
  for (int i = 0; i < 3; i++) {
    this->component_.update();
    this->advance_(1);
  }
  EXPECT_EQ(this->bus_.last_command(), 0xe4b8);
  EXPECT_FALSE(this->component_.status_has_warning());
}

TEST(SCD4XStartupTest, SampleWaitWorksAcrossMillisWrap) {
  delay(UINT32_MAX - millis() - 3000);  // NOLINT
  SCD4XBus bus;
  SCD4XComponent component;
  component.set_i2c_bus(&bus);
  component.set_i2c_address(0x62);
  component.set_temperature_offset(4.0f);
  run_startup(component);
  delay(3000);  // NOLINT
  for (int i = 0; i < 3; i++) {
    component.update();
    delay(1);  // NOLINT
    App.scheduler.call(millis());
  }
  EXPECT_EQ(bus.last_command(), 0xe4b8);
  EXPECT_FALSE(component.status_has_warning());
  component.mark_failed();
}

TEST_F(SCD4XTest, ForcedCalibrationDoesNotOverlapRecovery) {
  for (int i = 0; i < 3; i++) {
    this->advance_(5000);
    this->component_.update();
    this->advance_(1);
  }
  ASSERT_EQ(this->bus_.last_command(), 0x3f86);
  EXPECT_FALSE(this->component_.perform_forced_calibration(500));
  this->advance_(501);
  EXPECT_EQ(this->bus_.last_command(), 0x21b1);
  EXPECT_FALSE(this->component_.perform_forced_calibration(500));
}

TEST_F(SCD4XTest, ForcedCalibrationSuspendsDiagnosticsAndPendingPolls) {
  this->component_.set_ready_diagnostics(true);
  this->advance_(5000);
  this->component_.update();
  this->advance_(1);
  // An update during diagnostics must not schedule another poll.
  this->component_.update();
  ASSERT_TRUE(this->component_.perform_forced_calibration(500));
  const size_t commands = this->bus_.commands.size();
  this->component_.update();
  this->advance_(100);
  EXPECT_EQ(this->bus_.commands.size(), commands);
  this->advance_(401);
  EXPECT_EQ(this->bus_.last_command(), 0x21b1);
  const size_t after_calibration = this->bus_.commands.size();
  this->advance_(1000);
  EXPECT_EQ(this->bus_.commands.size(), after_calibration);
}

TEST_F(SCD4XTest, ForcedCalibrationBlocksAnAlreadyQueuedPoll) {
  this->component_.update();
  ASSERT_TRUE(this->component_.perform_forced_calibration(500));
  this->advance_(1);
  EXPECT_EQ(this->bus_.commands, (std::vector<uint16_t>{0x3f86}));
  this->advance_(500);
  EXPECT_EQ(this->bus_.commands, (std::vector<uint16_t>{0x3f86, 0x362f, 0x21b1}));
}

TEST_F(SCD4XTest, RestartsAfterThreeFailedPeriodicPolls) {
  this->advance_(5000);
  for (int i = 0; i < 3; i++) {
    this->component_.update();
    this->advance_(1);
  }
  EXPECT_EQ(this->bus_.last_command(), 0x3f86);
  this->advance_(501);
  EXPECT_EQ(this->bus_.last_command(), 0x21b1);
  this->bus_.ready_status = 1;
  this->component_.update();
  this->advance_(1);
  EXPECT_EQ(this->bus_.last_command(), 0x21b1);
  this->advance_(5001);
  this->component_.update();
  this->advance_(1);
  EXPECT_TRUE(this->co2_.has_state());
}

TEST_F(SCD4XTest, DiagnosticsWaitForReadyWithoutCountingEachCheckAsAPoll) {
  this->component_.set_ready_diagnostics(true);
  this->advance_(5000);
  this->component_.update();
  this->advance_(1);
  this->advance_(1001);
  EXPECT_EQ(this->bus_.last_command(), 0xe4b8);
  this->bus_.ready_status = 1;
  this->advance_(1001);
  EXPECT_TRUE(this->co2_.has_state());
  EXPECT_EQ(this->bus_.last_command(), 0xec05);

  this->bus_.ready_status = 0x8000;
  this->advance_(5000);
  this->component_.update();
  this->advance_(1);
  for (int i = 0; i < 10; i++)
    this->advance_(1001);
  EXPECT_EQ(this->bus_.last_command(), 0xe4b8);
  this->component_.update();
  this->advance_(1);
  for (int i = 0; i < 10; i++)
    this->advance_(1001);
  EXPECT_EQ(this->bus_.last_command(), 0xe4b8);
  this->component_.update();
  this->advance_(1);
  for (int i = 0; i < 10; i++)
    this->advance_(1001);
  EXPECT_EQ(this->bus_.last_command(), 0x3f86);
}

TEST_F(SCD4XTest, DiagnosticsDoNotEndBeforeTenSeconds) {
  this->component_.set_ready_diagnostics(true);
  this->advance_(5000);
  this->component_.update();
  this->advance_(1);
  const size_t initial_commands = this->bus_.commands.size();
  // The scheduler can run the first interval callback before one second.
  this->advance_(500);
  EXPECT_EQ(this->bus_.commands.size(), initial_commands);
  for (int i = 0; i < 9; i++)
    this->advance_(1000);
  this->bus_.ready_status = 1;
  this->advance_(1000);
  EXPECT_TRUE(this->co2_.has_state());
  EXPECT_EQ(this->bus_.last_command(), 0xec05);
}

TEST_F(SCD4XTest, LowPowerRestartWaitsForThirtySecondInterval) {
  this->component_.set_measurement_mode(LOW_POWER_PERIODIC);
  this->advance_(30000);
  for (int i = 0; i < 3; i++) {
    this->component_.update();
    this->advance_(1);
  }
  EXPECT_EQ(this->bus_.last_command(), 0x3f86);
  this->advance_(501);
  EXPECT_EQ(this->bus_.last_command(), 0x21ac);
  this->advance_(5001);
  this->component_.update();
  EXPECT_EQ(this->bus_.last_command(), 0x21ac);
  this->advance_(25000);
  this->bus_.ready_status = 1;
  this->component_.update();
  this->advance_(1);
  EXPECT_TRUE(this->co2_.has_state());
}

TEST_F(SCD4XTest, RestartLogMeasuresFromRecoveryWhenSingleShotStarts) {
  this->advance_(5000);
  for (int i = 0; i < 3; i++) {
    this->component_.update();
    this->advance_(1);
  }
  this->advance_(501);
  ASSERT_EQ(this->bus_.last_command(), 0x21b1);
  this->advance_(5001);
  this->component_.set_measurement_mode(SINGLE_SHOT);
  this->bus_.ready_status = 1;
  this->component_.update();

  const auto baud_rate = logger::global_logger->get_baud_rate();
  logger::global_logger->set_baud_rate(115200);
  ::testing::internal::CaptureStdout();
  this->advance_(5001);
  const std::string log = ::testing::internal::GetCapturedStdout();
  logger::global_logger->set_baud_rate(baud_rate);
  const std::string prefix = "First valid sample after restart: ";
  const auto position = log.find(prefix);
  ASSERT_NE(position, std::string::npos) << log;
  const auto elapsed = std::stoul(log.substr(position + prefix.size()));
  EXPECT_GE(elapsed, 10000U);
}

}  // namespace esphome::scd4x::testing
#endif
