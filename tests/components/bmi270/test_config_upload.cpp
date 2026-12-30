#ifdef USE_HOST

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include "esphome/components/bmi270/bmi270.h"
#include "esphome/components/bmi270/bmi270_config.h"
#include "esphome/components/bmi270/bmi270_legacy_config.h"

namespace esphome::bmi270::testing {

// Host builds upload in 256-byte bursts
static constexpr size_t MAX_BURST = 256;

// Feature registers 0x30 to 0x3F, one set per FEAT_PAGE
static constexpr uint8_t FEATURE_REG_FIRST = 0x30;
static constexpr uint8_t FEATURE_REGS = 16;
static constexpr uint8_t FEATURE_PAGES = 8;

// A BMI270 register file: writes go to consecutive registers, except INIT_DATA, which streams into
// the config memory at the word address set in INIT_ADDR_0/1, and the feature registers, which go
// to the page last written to FEAT_PAGE
class Bmi270Bus final : public i2c::I2CBus {
 public:
  std::array<uint8_t, 128> regs{};
  std::array<std::array<uint8_t, FEATURE_REGS>, FEATURE_PAGES> feature_pages{};
  std::array<uint8_t, std::max(sizeof(BMI270_LEGACY_CONFIG_FILE), sizeof(BMI270_STANDARD_CONFIG_FILE))> config_memory{};
  unsigned upload_writes{0};
  int fail_write_reg{-1};  // A register whose writes fail, or -1

  Bmi270Bus() {
    this->regs[BMI270_REG_CHIP_ID] = BMI270_CHIP_ID_VALUE;
    this->regs[BMI270_REG_INTERNAL_STATUS] = BMI270_INTERNAL_STATUS_INIT_OK;
  }

  uint8_t &reg_at(uint8_t reg) {
    reg &= 0x7F;
    if (reg >= FEATURE_REG_FIRST && reg < FEATURE_REG_FIRST + FEATURE_REGS)
      return this->feature_pages[this->regs[BMI270_REG_FEAT_PAGE] % FEATURE_PAGES][reg - FEATURE_REG_FIRST];
    return this->regs[reg];
  }

  // The little-endian word at reg on a feature page
  uint16_t feature_word(uint8_t page, uint8_t reg) const {
    const auto &regs = this->feature_pages[page];
    return regs[reg - FEATURE_REG_FIRST] | regs[reg - FEATURE_REG_FIRST + 1] << 8;
  }

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    if (size == 0)
      return i2c::ERROR_INVALID_ARGUMENT;
    uint8_t reg = data[0];
    if (size > 1 && reg == this->fail_write_reg)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    if (size > 1) {
      if (reg == BMI270_REG_INIT_ADDR_0 || reg == BMI270_REG_INIT_ADDR_0 + 1 || reg == BMI270_REG_INIT_DATA)
        ++this->upload_writes;
      if (reg == BMI270_REG_INIT_DATA) {
        size_t offset =
            2 * ((this->regs[BMI270_REG_INIT_ADDR_0] & 0x0F) | (this->regs[BMI270_REG_INIT_ADDR_0 + 1] << 4));
        if (offset + size - 1 > this->config_memory.size())
          return i2c::ERROR_INVALID_ARGUMENT;
        std::memcpy(this->config_memory.data() + offset, data + 1, size - 1);
      } else {
        for (size_t i = 1; i < size; i++)
          this->reg_at(reg + i - 1) = data[i];
      }
    }
    for (size_t i = 0; i < out_size; i++)
      out[i] = this->reg_at(reg + i);
    return i2c::ERROR_OK;
  }
};

TEST(BMI270ConfigUpload, UploadsTheWholeConfigFileInOrder) {
  for (const auto *variant : {&BMI270_STANDARD_VARIANT, &BMI270_LEGACY_VARIANT}) {
    SCOPED_TRACE(variant == &BMI270_LEGACY_VARIANT ? "legacy" : "standard");
    Bmi270Bus bus;
    const BMI270Settings settings{.variant = variant};
    BMI270Component imu(&settings);
    imu.set_i2c_bus(&bus);
    imu.set_i2c_address(0x68);
    imu.setup();

    EXPECT_FALSE(imu.is_failed());
    EXPECT_EQ(0, std::memcmp(bus.config_memory.data(), variant->file, variant->size));
    EXPECT_EQ(bus.regs[BMI270_REG_INIT_CTRL], BMI270_INIT_CTRL_LOAD_DONE);
    // One INIT_ADDR write and one INIT_DATA write per burst
    EXPECT_EQ(bus.upload_writes, 2 * ((variant->size + MAX_BURST - 1) / MAX_BURST));
  }
}

// Rows on several pages, as code generation emits them: sorted by page
static constexpr BMI270FeatureRow ROWS[] = {
    {0x01, 0x3C, 0xE00A}, {0x01, 0x3E, 0xB8CD}, {0x02, 0x30, 0xE005},
    {0x02, 0x32, 0xB08F}, {0x02, 0x34, 0x00FA}, {0x03, 0x3E, 0x0003},
};

TEST(BMI270ConfigUpload, WritesTheSettings) {
  Bmi270Bus bus;
  const BMI270Settings settings{
      .variant = &BMI270_STANDARD_VARIANT,
      .feature_rows = ROWS,
      .feature_row_count = sizeof(ROWS) / sizeof(ROWS[0]),
      .int_map = {0x00, 0x20},
      .io_ctrl = {0x0E, 0x18},
      .pwr_conf = 0x01,
  };
  BMI270Component imu(&settings);
  imu.set_i2c_bus(&bus);
  imu.set_i2c_address(0x68);
  imu.setup();

  EXPECT_FALSE(imu.is_failed());
  for (const auto &row : ROWS)
    EXPECT_EQ(bus.feature_word(row.page, row.reg), row.word) << "page " << +row.page << " reg " << +row.reg;
  EXPECT_EQ(bus.regs[BMI270_REG_INT1_MAP_FEAT], 0x00);
  EXPECT_EQ(bus.regs[BMI270_REG_INT1_MAP_FEAT + 1], 0x20);
  EXPECT_EQ(bus.regs[BMI270_REG_INT1_IO_CTRL], 0x0E);
  EXPECT_EQ(bus.regs[BMI270_REG_INT1_IO_CTRL + 1], 0x18);
  EXPECT_EQ(bus.regs[BMI270_REG_PWR_CONF], 0x01);
}

static uint8_t s_feature_status;
static uint8_t s_feature_activity;
static unsigned s_feature_status_calls;
static void record_feature_status(uint8_t status, uint8_t activity) {
  s_feature_status = status;
  s_feature_activity = activity;
  ++s_feature_status_calls;
}
static void ignore_magnetometer(const bmm150::BMM150Data & /*data*/) {}

TEST(BMI270Update, PublishesIntStatus0AndFeatureActivityWithAndWithoutTheMagnetometerBurst) {
  for (const bool with_mag : {false, true}) {
    SCOPED_TRACE(with_mag ? "with BMM150" : "without BMM150");
    Bmi270Bus bus;
    // AUX_X_LSB answers the BMM150 chip ID read during setup
    bus.regs[BMI270_REG_AUX_X_LSB] = bmm150::BMM150_CHIP_ID_VALUE;
    const BMI270Settings settings{.variant = &BMI270_STANDARD_VARIANT};
    BMI270Component imu(&settings);
    imu.set_i2c_bus(&bus);
    imu.set_i2c_address(0x68);
    if (with_mag) {
      imu.set_aux_device(BMI270_AUX_DEVICE_BMM150);
      imu.set_magnetometer_publisher(ignore_magnetometer);
    }
    imu.set_feature_status_publisher(record_feature_status);
    imu.setup();
    ASSERT_FALSE(imu.is_failed());

    // Neighbouring registers differ, so a wrong offset publishes another value
    bus.regs[BMI270_REG_INT_STATUS_0 - 1] = 0x11;
    bus.regs[BMI270_REG_INT_STATUS_0] = 0x44;
    bus.regs[BMI270_REG_INT_STATUS_0 + 1] = 0x22;
    bus.regs[BMI270_REG_FEAT_ACT - 1] = 0x33;
    bus.regs[BMI270_REG_FEAT_ACT] = 0x55;
    bus.regs[BMI270_REG_FEAT_ACT + 1] = 0x66;
    s_feature_status_calls = 0;
    imu.update();
    EXPECT_EQ(s_feature_status_calls, 1u);
    EXPECT_EQ(s_feature_status, 0x44);
    EXPECT_EQ(s_feature_activity, 0x55);
  }
}

TEST(BMI270Update, ReportsTapsOnTheConfiguredAxis) {
  Bmi270Bus bus;
  const BMI270Settings settings{.variant = &BMI270_LEGACY_VARIANT, .tap_axis = 1};
  BMI270Component imu(&settings);
  imu.set_i2c_bus(&bus);
  imu.set_i2c_address(0x68);
  std::array<unsigned, 3> calls{};
  std::array<uint8_t, 3> axes{};
  imu.add_on_tap_callback([&](uint8_t axis, bool negative) {
    ++calls[0];
    axes[0] = axis;
    EXPECT_FALSE(negative);
  });
  imu.add_on_double_tap_callback([&](uint8_t axis, bool /*negative*/) {
    ++calls[1];
    axes[1] = axis;
  });
  imu.add_on_triple_tap_callback([&](uint8_t axis, bool /*negative*/) {
    ++calls[2];
    axes[2] = axis;
  });
  imu.setup();
  ASSERT_FALSE(imu.is_failed());

  // ORIENT_ACT holds a single and a triple tap, but INT_STATUS_0 has no tap yet
  bus.regs[BMI270_REG_FEAT_ACT] = BMI270_SINGLE_TAP | BMI270_TRIPLE_TAP;
  imu.update();
  EXPECT_EQ(calls, (std::array<unsigned, 3>{0, 0, 0}));

  bus.regs[BMI270_REG_INT_STATUS_0] = BMI270_INT_STATUS_TAP;
  imu.update();
  EXPECT_EQ(calls, (std::array<unsigned, 3>{1, 0, 1}));
  EXPECT_EQ(axes[0], 1);
  EXPECT_EQ(axes[2], 1);

  bus.regs[BMI270_REG_FEAT_ACT] = BMI270_DOUBLE_TAP;
  imu.update();
  EXPECT_EQ(calls, (std::array<unsigned, 3>{1, 1, 1}));
  EXPECT_EQ(axes[1], 1);
}

TEST(BMI270Update, SetsTheTapThresholdAndRestoresPowerSave) {
  Bmi270Bus bus;
  // Advanced power save and FIFO self wakeup on
  const BMI270Settings settings{.variant = &BMI270_LEGACY_VARIANT, .pwr_conf = 0x03};
  BMI270Component imu(&settings);
  imu.set_i2c_bus(&bus);
  imu.set_i2c_address(0x68);
  imu.call();
  ASSERT_TRUE(imu.is_ready());

  // 1 g is 12.8 steps of 78.125 mg, rounded to 13
  imu.set_tap_threshold(1.0f);
  EXPECT_EQ(bus.feature_word(BMI270_TAP_2_PAGE, BMI270_REG_TAP_2), 13);
  EXPECT_EQ(bus.regs[BMI270_REG_PWR_CONF], 0x03);
  EXPECT_FALSE(imu.status_has_warning());

  // 18 g is above the 205-step maximum, so it is clamped
  imu.set_tap_threshold(18.0f);
  EXPECT_EQ(bus.feature_word(BMI270_TAP_2_PAGE, BMI270_REG_TAP_2), BMI270_TAP_THRESHOLD_MAX);

  // A value beyond the integer range is still clamped to the maximum, not wrapped
  imu.set_tap_threshold(1e10f);
  EXPECT_EQ(bus.feature_word(BMI270_TAP_2_PAGE, BMI270_REG_TAP_2), BMI270_TAP_THRESHOLD_MAX);

  // Negative and NaN values become 0 steps
  imu.set_tap_threshold(-1e10f);
  EXPECT_EQ(bus.feature_word(BMI270_TAP_2_PAGE, BMI270_REG_TAP_2), 0);
  imu.set_tap_threshold(NAN);
  EXPECT_EQ(bus.feature_word(BMI270_TAP_2_PAGE, BMI270_REG_TAP_2), 0);
  imu.set_tap_threshold(18.0f);

  // A failed write keeps the old threshold, restores power save and sets a warning
  bus.fail_write_reg = BMI270_REG_TAP_2;
  imu.set_tap_threshold(0.3f);
  EXPECT_EQ(bus.feature_word(BMI270_TAP_2_PAGE, BMI270_REG_TAP_2), BMI270_TAP_THRESHOLD_MAX);
  EXPECT_EQ(bus.regs[BMI270_REG_PWR_CONF], 0x03);
  EXPECT_TRUE(imu.status_has_warning());

  // The next successful change clears it
  bus.fail_write_reg = -1;
  imu.set_tap_threshold(0.3f);
  EXPECT_EQ(bus.feature_word(BMI270_TAP_2_PAGE, BMI270_REG_TAP_2), 4);
  EXPECT_FALSE(imu.status_has_warning());
}

}  // namespace esphome::bmi270::testing

#endif
