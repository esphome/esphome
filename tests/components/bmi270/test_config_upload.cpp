#ifdef USE_HOST

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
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

// Any motion, no motion and significant motion, as in the component test config
static constexpr uint16_t ANY_MOTION_1 = 0xE00A, ANY_MOTION_2 = 0xB8CD;
static constexpr uint16_t NO_MOTION_1 = 0xE005, NO_MOTION_2 = 0xB08F;
static constexpr uint16_t SIG_MOTION_1 = 0x00FA, SIG_MOTION_2 = 0x0003;

TEST(BMI270ConfigUpload, WritesTheSettings) {
  Bmi270Bus bus;
  const BMI270Settings settings{
      .variant = &BMI270_STANDARD_VARIANT,
      .feature_words = {{ANY_MOTION_1, ANY_MOTION_2}, {NO_MOTION_1, NO_MOTION_2}, {SIG_MOTION_1, SIG_MOTION_2}},
      .int_map = {0x00, 0x20},
      .io_ctrl = {0x0E, 0x18},
      .pwr_conf = 0x01,
  };
  BMI270Component imu(&settings);
  imu.set_i2c_bus(&bus);
  imu.set_i2c_address(0x68);
  imu.setup();

  EXPECT_FALSE(imu.is_failed());
  // The standard file: any motion on page 1, no motion and significant motion on page 2
  EXPECT_EQ(bus.feature_word(1, 0x3C), ANY_MOTION_1);
  EXPECT_EQ(bus.feature_word(1, 0x3E), ANY_MOTION_2);
  EXPECT_EQ(bus.feature_word(2, 0x30), NO_MOTION_1);
  EXPECT_EQ(bus.feature_word(2, 0x32), NO_MOTION_2);
  EXPECT_EQ(bus.feature_word(2, 0x34), SIG_MOTION_1);
  EXPECT_EQ(bus.feature_word(2, 0x3E), SIG_MOTION_2);
  EXPECT_EQ(bus.regs[BMI270_REG_INT1_MAP_FEAT], 0x00);
  EXPECT_EQ(bus.regs[BMI270_REG_INT1_MAP_FEAT + 1], 0x20);
  EXPECT_EQ(bus.regs[BMI270_REG_INT1_IO_CTRL], 0x0E);
  EXPECT_EQ(bus.regs[BMI270_REG_INT1_IO_CTRL + 1], 0x18);
  EXPECT_EQ(bus.regs[BMI270_REG_PWR_CONF], 0x01);
}

TEST(BMI270ConfigUpload, WritesTheLegacySettingsAndTapWords) {
  Bmi270Bus bus;
  const BMI270Settings settings{
      .variant = &BMI270_LEGACY_VARIANT,
      .feature_words = {{ANY_MOTION_1, ANY_MOTION_2}, {NO_MOTION_1, NO_MOTION_2}, {SIG_MOTION_1, SIG_MOTION_2}},
      .tap_words = {0x0043, 0x0009, 0x0082, 0x0050, 0x0001, 0x0002},
  };
  BMI270Component imu(&settings);
  imu.set_i2c_bus(&bus);
  imu.set_i2c_address(0x68);
  imu.setup();

  EXPECT_FALSE(imu.is_failed());
  // The legacy file: any motion and no motion on page 1, significant motion on page 3
  EXPECT_EQ(bus.feature_word(1, 0x36), ANY_MOTION_1);
  EXPECT_EQ(bus.feature_word(1, 0x38), ANY_MOTION_2);
  EXPECT_EQ(bus.feature_word(1, 0x3A), NO_MOTION_1);
  EXPECT_EQ(bus.feature_word(1, 0x3C), NO_MOTION_2);
  EXPECT_EQ(bus.feature_word(3, 0x34), SIG_MOTION_1);
  EXPECT_EQ(bus.feature_word(3, 0x3E), SIG_MOTION_2);
  // TAP_1 to TAP_4 on page 5, TAP_5 and TAP_6 on page 6
  EXPECT_EQ(bus.feature_word(5, 0x30), 0x0043);
  EXPECT_EQ(bus.feature_word(5, 0x34), 0x0009);
  EXPECT_EQ(bus.feature_word(5, 0x36), 0x0082);
  EXPECT_EQ(bus.feature_word(5, 0x3E), 0x0050);
  EXPECT_EQ(bus.feature_word(6, 0x30), 0x0001);
  EXPECT_EQ(bus.feature_word(6, 0x34), 0x0002);
}

}  // namespace esphome::bmi270::testing

#endif
