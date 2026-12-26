#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "esphome/components/icm426xx/icm426xx.h"
#include "esphome/core/hal.h"

namespace esphome::icm426xx::testing {

// WHO_AM_I values from TDK's datasheets: ICM-42605 DS-000292, ICM-42688-P DS-000347;
// the ICM-42627's from the chip itself
static constexpr uint8_t ICM42627 = 0x20;
static constexpr uint8_t ICM42605 = 0x42;
static constexpr uint8_t ICM42688P = 0x47;

static constexpr uint8_t DEVICE_CONFIG = 0x11;
static constexpr uint8_t TEMP_DATA1 = 0x1D;
static constexpr uint8_t PWR_MGMT0 = 0x4E;
static constexpr uint8_t GYRO_CONFIG0 = 0x4F;
static constexpr uint8_t ACCEL_CONFIG0 = 0x50;
static constexpr uint8_t WHO_AM_I = 0x75;
static constexpr uint8_t BANK_SEL = 0x76;

// A register file that answers for bank 0 only and records every write
class FakeBus final : public i2c::I2CBus {
 public:
  std::array<uint8_t, 128> regs{};
  std::vector<std::pair<uint8_t, uint8_t>> writes;
  bool fail{false};

  explicit FakeBus(uint8_t who_am_i) {
    this->regs[WHO_AM_I] = who_am_i;
    this->set_sample({INT16_MIN, INT16_MIN, INT16_MIN, INT16_MIN, INT16_MIN, INT16_MIN, INT16_MIN});
  }

  // Temperature, accelerometer X, Y, Z, gyroscope X, Y, Z
  void set_sample(const std::array<int16_t, 7> &words) {
    for (size_t i = 0; i < words.size(); i++) {
      const auto word = static_cast<uint16_t>(words[i]);
      this->regs[TEMP_DATA1 + 2 * i] = word >> 8;
      this->regs[TEMP_DATA1 + 2 * i + 1] = word & 0xFF;
    }
  }

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    if (this->fail || size == 0)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    for (size_t i = 1; i < size; i++) {
      this->regs[data[0] + i - 1] = data[i];
      this->writes.emplace_back(data[0] + i - 1, data[i]);
    }
    for (size_t i = 0; i < out_size; i++)
      out[i] = this->regs[BANK_SEL] == 0 ? this->regs[data[0] + i] : 0;
    return i2c::ERROR_OK;
  }
};

// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
static motion::MotionData s_data;
static unsigned s_data_calls;
static float s_temperature;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)
static void record_data(const motion::MotionData &data) {
  s_data = data;
  ++s_data_calls;
}
static void record_temperature(float temperature) { s_temperature = temperature; }

class ICM426xxTest : public ::testing::Test {
 protected:
  void SetUp() override {
    s_data = {};
    s_data_calls = 0;
    s_temperature = NAN;
  }
  static void start(ICM426xxComponent &imu, FakeBus &bus) {
    imu.set_i2c_bus(&bus);
    imu.set_i2c_address(0x68);
    imu.set_data_publisher(record_data);
    imu.set_temperature_publisher(record_temperature);
    imu.setup();
  }
};

TEST_F(ICM426xxTest, AcceptsTheSupportedChips) {
  for (const uint8_t who_am_i : {ICM42605, ICM42627, ICM42688P}) {
    FakeBus bus(who_am_i);
    ICM426xxComponent imu;
    start(imu, bus);
    EXPECT_FALSE(imu.is_failed()) << "WHO_AM_I 0x" << std::hex << +who_am_i;
  }
}

// The ICM-42607 (0x60, 0x67) keeps WHO_AM_I at the same address but its other registers elsewhere, and the
// ICM-42686-P (0x44) has other ranges behind the same codes
TEST_F(ICM426xxTest, RejectsOtherChipsWithoutConfiguringThem) {
  for (const uint8_t who_am_i : {0x00, 0x44, 0x60, 0x67, 0xFF}) {
    FakeBus bus(who_am_i);
    ICM426xxComponent imu;
    start(imu, bus);
    EXPECT_TRUE(imu.is_failed()) << "WHO_AM_I 0x" << std::hex << +who_am_i;
    // Only the bank was selected
    ASSERT_EQ(bus.writes.size(), 1u);
    EXPECT_EQ(bus.writes[0].first, BANK_SEL);
  }
}

// The calibration actions read the chip without update()'s own check for a failed component
TEST_F(ICM426xxTest, DoesNotCalibrateARejectedChip) {
  FakeBus bus(0x44);
  bus.set_sample({0, 4096, 0, 8192, 0, 0, 0});
  ICM426xxComponent imu;
  start(imu, bus);
  EXPECT_FALSE(imu.calibrate_level());
  EXPECT_FALSE(imu.calibrate_heading());
  EXPECT_TRUE(std::isnan(s_temperature));
}

TEST_F(ICM426xxTest, FailsWithoutAnAnswer) {
  FakeBus bus(ICM42627);
  bus.fail = true;
  ICM426xxComponent imu;
  start(imu, bus);
  EXPECT_TRUE(imu.is_failed());
}

TEST_F(ICM426xxTest, LeavesAnotherBankThenResetsConfiguresAndStarts) {
  FakeBus bus(ICM42627);
  bus.regs[BANK_SEL] = 4;
  ICM426xxComponent imu;
  imu.set_accel_range(ICM426XX_ACCEL_RANGE_2G);
  imu.set_accel_odr(ICM426XX_ODR_500);
  imu.set_gyro_range(ICM426XX_GYRO_RANGE_125);
  imu.set_gyro_odr(ICM426XX_ODR_12_5);
  start(imu, bus);

  EXPECT_FALSE(imu.is_failed());
  const std::vector<std::pair<uint8_t, uint8_t>> expected{
      {BANK_SEL, 0x00}, {DEVICE_CONFIG, 0x01}, {GYRO_CONFIG0, 0x8B}, {ACCEL_CONFIG0, 0x6F}, {PWR_MGMT0, 0x0F},
  };
  EXPECT_EQ(bus.writes, expected);
}

TEST_F(ICM426xxTest, ScalesEveryRange) {
  const std::pair<ICM426xxAccelRange, float> accel_ranges[] = {
      {ICM426XX_ACCEL_RANGE_2G, 2.0f},
      {ICM426XX_ACCEL_RANGE_4G, 4.0f},
      {ICM426XX_ACCEL_RANGE_8G, 8.0f},
      {ICM426XX_ACCEL_RANGE_16G, 16.0f},
  };
  const std::pair<ICM426xxGyroRange, float> gyro_ranges[] = {
      {ICM426XX_GYRO_RANGE_125, 125.0f},   {ICM426XX_GYRO_RANGE_250, 250.0f},   {ICM426XX_GYRO_RANGE_500, 500.0f},
      {ICM426XX_GYRO_RANGE_1000, 1000.0f}, {ICM426XX_GYRO_RANGE_2000, 2000.0f},
  };
  for (const auto &[accel_range, accel_max] : accel_ranges) {
    for (const auto &[gyro_range, gyro_max] : gyro_ranges) {
      FakeBus bus(ICM42627);
      ICM426xxComponent imu;
      imu.set_accel_range(accel_range);
      imu.set_gyro_range(gyro_range);
      start(imu, bus);
      // Half, minus a quarter and an eighth of full scale; the gyroscope the other way round
      bus.set_sample({0, 16384, -8192, 4096, -16384, 8192, -4096});
      imu.update();
      EXPECT_FLOAT_EQ(s_data.acceleration[0], accel_max / 2);
      EXPECT_FLOAT_EQ(s_data.acceleration[1], -accel_max / 4);
      EXPECT_FLOAT_EQ(s_data.acceleration[2], accel_max / 8);
      EXPECT_FLOAT_EQ(s_data.angular_rate[0], -gyro_max / 2);
      EXPECT_FLOAT_EQ(s_data.angular_rate[1], gyro_max / 4);
      EXPECT_FLOAT_EQ(s_data.angular_rate[2], -gyro_max / 8);
    }
  }
}

TEST_F(ICM426xxTest, PublishesTheTemperature) {
  FakeBus bus(ICM42627);
  ICM426xxComponent imu;
  start(imu, bus);
  bus.set_sample({0, 0, 0, 8192, 0, 0, 0});
  imu.update();
  EXPECT_FLOAT_EQ(s_temperature, 25.0f);
  bus.set_sample({-6624, 0, 0, 8192, 0, 0, 0});
  imu.update();
  EXPECT_NEAR(s_temperature, -25.0f, 0.001f);
}

TEST_F(ICM426xxTest, PublishesNothingBeforeTheFirstSample) {
  FakeBus bus(ICM42627);
  ICM426xxComponent imu;
  start(imu, bus);
  // The accelerometer starts before the gyroscope
  bus.set_sample({100, 0, 0, 8192, INT16_MIN, INT16_MIN, INT16_MIN});
  imu.update();
  EXPECT_EQ(s_data_calls, 0u);
  EXPECT_TRUE(std::isnan(s_temperature));
  EXPECT_FALSE(imu.calibrate_level());
  EXPECT_FALSE(imu.status_has_warning());

  bus.set_sample({100, 0, 0, 8192, 0, 0, 0});
  imu.update();
  EXPECT_EQ(s_data_calls, 1u);
}

// A chip that lost power still answers, with its sensors off
TEST_F(ICM426xxTest, WarnsWhenTheSamplesStop) {
  FakeBus bus(ICM42627);
  ICM426xxComponent imu;
  start(imu, bus);
  bus.set_sample({0, 0, 0, 8192, 0, 0, 0});
  imu.update();
  bus.set_sample({INT16_MIN, INT16_MIN, INT16_MIN, INT16_MIN, INT16_MIN, INT16_MIN, INT16_MIN});
  delay(510);  // NOLINT: past the time the sensors get to start
  for (int i = 0; i < 3; i++) {
    imu.update();
    EXPECT_TRUE(imu.status_has_warning());
  }
  EXPECT_EQ(s_data_calls, 1u);

  bus.set_sample({0, 0, 0, 8192, 0, 0, 0});
  imu.update();
  EXPECT_EQ(s_data_calls, 2u);
  EXPECT_FALSE(imu.status_has_warning());
}

// One axis at the end of its range is a reading, not a missing sample
TEST_F(ICM426xxTest, PublishesAnAxisAtFullScale) {
  FakeBus bus(ICM42627);
  ICM426xxComponent imu;
  start(imu, bus);
  bus.set_sample({0, INT16_MIN, 0, 0, 0, 0, INT16_MIN});
  imu.update();
  EXPECT_EQ(s_data_calls, 1u);
  EXPECT_FLOAT_EQ(s_data.acceleration[0], -4.0f);
  EXPECT_FLOAT_EQ(s_data.angular_rate[2], -2000.0f);
}

TEST_F(ICM426xxTest, WarnsAndPublishesNothingWhileTheChipDoesNotAnswer) {
  FakeBus bus(ICM42627);
  ICM426xxComponent imu;
  start(imu, bus);
  bus.set_sample({0, 0, 0, 8192, 0, 0, 0});
  bus.fail = true;
  imu.update();
  EXPECT_EQ(s_data_calls, 0u);
  EXPECT_TRUE(imu.status_has_warning());
  bus.fail = false;
  imu.update();
  EXPECT_EQ(s_data_calls, 1u);
  EXPECT_FALSE(imu.status_has_warning());
}

}  // namespace esphome::icm426xx::testing
