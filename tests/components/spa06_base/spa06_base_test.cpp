#include <gtest/gtest.h>

#include <array>

#include "esphome/components/spa06_base/spa06_base.h"

namespace esphome::spa06_base::testing {

/// Register file standing in for the chip. A soft reset is recorded when SOFT_RST (bits 3:0 of RESET) is 1001.
class FakeSPA06 : public SPA06Component {
 public:
  std::array<uint8_t, SPA06_INVALID_CMD> registers{};
  int soft_resets{0};
  bool fifo_flushed{false};

  FakeSPA06() { this->registers[SPA06_MEAS_CFG] = 0xC0; }  // COEF_RDY and SENSOR_RDY, reset value

  bool int_prs() const { return this->int_status_.bit.int_prs; }
  bool int_tmp() const { return this->int_status_.bit.int_tmp; }
  bool int_fifo_full() const { return this->int_status_.bit.int_fifo_full; }
  void set_int_status(uint8_t value) { this->int_status_.reg = value; }

 protected:
  bool spa_read_byte(uint8_t reg, uint8_t *data) override { return this->spa_read_bytes(reg, data, 1); }
  bool spa_write_byte(uint8_t reg, uint8_t data) override { return this->spa_write_bytes(reg, &data, 1); }
  bool spa_read_bytes(uint8_t reg, uint8_t *data, size_t len) override {
    for (size_t i = 0; i < len; i++)
      data[i] = this->registers[reg + i];
    return true;
  }
  bool spa_write_bytes(uint8_t reg, uint8_t *data, size_t len) override {
    for (size_t i = 0; i < len; i++) {
      uint8_t r = reg + i;
      if (r == SPA06_RESET) {
        if ((data[i] & 0x0F) == 0x09)
          this->soft_resets++;
        if ((data[i] & 0x80) != 0)
          this->fifo_flushed = true;
        continue;
      }
      this->registers[r] = data[i];
    }
    return true;
  }
};

// SPA06-003 datasheet v2.0, section 7.9: FIFO_FLUSH is bit 7, SOFT_RST is bits 3:0 ("write 1001")
TEST(SPA06SoftReset, SetupWritesSoftResetCode) {
  FakeSPA06 chip;
  chip.setup();
  EXPECT_FALSE(chip.is_failed());
  EXPECT_EQ(chip.soft_resets, 1);
  EXPECT_TRUE(chip.fifo_flushed);
}

// SPA06-003 datasheet v2.0, section 7.7: INT_FIFO_FULL is bit 2, INT_TMP bit 1, INT_PRS bit 0
TEST(SPA06Registers, InterruptStatusBits) {
  FakeSPA06 chip;
  chip.set_int_status(0x01);
  EXPECT_TRUE(chip.int_prs());
  EXPECT_FALSE(chip.int_tmp());
  EXPECT_FALSE(chip.int_fifo_full());
  chip.set_int_status(0x02);
  EXPECT_TRUE(chip.int_tmp());
  chip.set_int_status(0x04);
  EXPECT_TRUE(chip.int_fifo_full());
  EXPECT_FALSE(chip.int_prs());
}

}  // namespace esphome::spa06_base::testing
