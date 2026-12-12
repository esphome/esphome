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

// A BMI270 register file: writes go to consecutive registers, except INIT_DATA, which streams into
// the config memory at the word address set in INIT_ADDR_0/1
class Bmi270Bus final : public i2c::I2CBus {
 public:
  std::array<uint8_t, 128> regs{};
  std::array<uint8_t, std::max(sizeof(BMI270_LEGACY_CONFIG_FILE), sizeof(BMI270_STANDARD_CONFIG_FILE))> config_memory{};
  unsigned upload_writes{0};

  Bmi270Bus() {
    this->regs[BMI270_REG_CHIP_ID] = BMI270_CHIP_ID_VALUE;
    this->regs[BMI270_REG_INTERNAL_STATUS] = BMI270_INTERNAL_STATUS_INIT_OK;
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
          this->regs[(reg + i - 1) & 0x7F] = data[i];
      }
    }
    for (size_t i = 0; i < out_size; i++)
      out[i] = this->regs[(reg + i) & 0x7F];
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

TEST(BMI270ConfigUpload, WritesTheSettings) {
  Bmi270Bus bus;
  const BMI270Settings settings{
      .variant = &BMI270_STANDARD_VARIANT,
      .feature_words = {{0, 0}, {0xE005, 0xB08F}, {0, 0}},
      .int_map = {0x00, 0x20},
      .io_ctrl = {0x0E, 0x18},
      .pwr_conf = 0x01,
  };
  BMI270Component imu(&settings);
  imu.set_i2c_bus(&bus);
  imu.set_i2c_address(0x68);
  imu.setup();

  EXPECT_FALSE(imu.is_failed());
  // No motion sits on feature page 2 at 0x30 in the standard file
  EXPECT_EQ(bus.regs[BMI270_REG_FEAT_PAGE], 0x02);
  EXPECT_EQ(bus.regs[0x30], 0x05);
  EXPECT_EQ(bus.regs[0x31], 0xE0);
  EXPECT_EQ(bus.regs[0x32], 0x8F);
  EXPECT_EQ(bus.regs[0x33], 0xB0);
  EXPECT_EQ(bus.regs[BMI270_REG_INT1_MAP_FEAT], 0x00);
  EXPECT_EQ(bus.regs[BMI270_REG_INT1_MAP_FEAT + 1], 0x20);
  EXPECT_EQ(bus.regs[BMI270_REG_INT1_IO_CTRL], 0x0E);
  EXPECT_EQ(bus.regs[BMI270_REG_INT1_IO_CTRL + 1], 0x18);
  EXPECT_EQ(bus.regs[BMI270_REG_PWR_CONF], 0x01);
}

TEST(BMI270ConfigUpload, WritesTheTapWords) {
  Bmi270Bus bus;
  const BMI270Settings settings{
      .variant = &BMI270_LEGACY_VARIANT,
      .tap_words = {0x0043, 0x0009, 0x0082, 0x0050, 0x0001, 0x0000},
  };
  BMI270Component imu(&settings);
  imu.set_i2c_bus(&bus);
  imu.set_i2c_address(0x68);
  imu.setup();

  EXPECT_FALSE(imu.is_failed());
  // TAP_1 to TAP_4 on page 5, then TAP_5 and TAP_6 on page 6; this bus has no pages,
  // so the page 6 words replace TAP_1 and TAP_2
  EXPECT_EQ(bus.regs[BMI270_REG_FEAT_PAGE], 0x06);
  EXPECT_EQ(bus.regs[0x30], 0x01);
  EXPECT_EQ(bus.regs[0x34], 0x00);
  EXPECT_EQ(bus.regs[0x36], 0x82);
  EXPECT_EQ(bus.regs[0x3E], 0x50);
}

}  // namespace esphome::bmi270::testing

#endif
