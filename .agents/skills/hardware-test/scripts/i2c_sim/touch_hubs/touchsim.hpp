#pragma once
// Simulated touch chips for esphome#22634: one fake I2C bus with a 256-byte register file per address
// (cap1188 0x29, mpr121 0x5A, ttp229_lsf 0x57, sx1509 0x3E) and fake GPIO pins for ttp229_bsf.
#include <cstring>
#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace touchsim {
static constexpr uint8_t ADDRS[] = {0x29, 0x5A, 0x57, 0x3E};
static constexpr size_t NADDR = sizeof(ADDRS);

struct Bus final : public esphome::i2c::I2CBus {
  uint8_t regs[NADDR][256];
  uint32_t reads{0}, writes{0};
  Bus() {
    memset(regs, 0, sizeof regs);
    // cap1188 IDs
    regs[0][0xFD] = 0x50;
    regs[0][0xFE] = 0x5D;
    regs[0][0xFF] = 0x83;
    // sx1509: RegInterruptMaskA/B reset value reads 0xFF00, key data idle (inverted, so 0xFF)
    regs[3][0x13] = 0xFF;
    regs[3][0x14] = 0x00;
    regs[3][0x27] = 0xFF;
    regs[3][0x28] = 0xFF;
  }
  int idx(uint8_t a) const {
    for (size_t i = 0; i < NADDR; i++)
      if (ADDRS[i] == a)
        return i;
    return -1;
  }
  uint8_t *file(uint8_t a) { return regs[idx(a)]; }
  esphome::i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                                      size_t out_size) override {
    int i = this->idx(address);
    if (i < 0)
      return esphome::i2c::ERROR_NOT_ACKNOWLEDGED;
    uint8_t reg = size > 0 ? data[0] : 0;
    if (size > 1) {
      this->writes++;
      // the input registers belong to the script; drop driver writes to them
      for (size_t k = 1; k < size; k++) {
        uint8_t r = reg + k - 1;
        bool input = (ADDRS[i] == 0x5A && r <= 0x01) || (ADDRS[i] == 0x29 && r == 0x03) ||
                     (ADDRS[i] == 0x3E && (r == 0x27 || r == 0x28));
        if (!input)
          this->regs[i][r] = data[k];
      }
    }
    if (out_size) {
      this->reads++;
      for (size_t k = 0; k < out_size; k++)
        out[k] = this->regs[i][(uint8_t) (reg + k)];
    }
    return esphome::i2c::ERROR_OK;
  }
};
inline Bus bus;

// ttp229_bsf: SDO reads high (data valid) when idle; each SCL falling edge moves to the next bit, and the
// driver reads a touched channel as SDO low.
inline uint16_t bsf_pattern{0};
inline int bsf_bit{-1};
inline uint32_t bsf_frames{0};
class SdoPin final : public esphome::GPIOPin {
 public:
  void setup() override {}
  void pin_mode(esphome::gpio::Flags) override {}
  esphome::gpio::Flags get_flags() const override { return esphome::gpio::FLAG_INPUT; }
  bool digital_read() override {
    if (bsf_bit < 0)
      return true;
    return !((bsf_pattern >> bsf_bit) & 1);
  }
  void digital_write(bool) override {}
  size_t dump_summary(char *buffer, size_t len) const override { return snprintf(buffer, len, "fake SDO"); }
};
class SclPin final : public esphome::GPIOPin {
 public:
  void setup() override {}
  void pin_mode(esphome::gpio::Flags) override {}
  esphome::gpio::Flags get_flags() const override { return esphome::gpio::FLAG_OUTPUT; }
  bool digital_read() override { return this->level_; }
  void digital_write(bool v) override {
    if (this->level_ && !v)
      bsf_bit++;
    if (!this->level_ && v && bsf_bit >= 15) {
      bsf_bit = -1;
      bsf_frames++;
    }
    this->level_ = v;
  }
  size_t dump_summary(char *buffer, size_t len) const override { return snprintf(buffer, len, "fake SCL"); }

 protected:
  bool level_{true};
};
inline SdoPin sdo;
inline SclPin scl;

inline uint16_t rev16(uint16_t v) {
  uint16_t r = 0;
  for (int i = 0; i < 16; i++)
    if (v & (1 << i))
      r |= 1 << (15 - i);
  return r;
}
// One touch state for every chip. sx_row/sx_col < 0 means no key.
inline void set_state(const char *name, uint8_t cap, uint16_t mpr, uint16_t lsf, uint16_t bsf, int sx_row, int sx_col) {
  bus.file(0x29)[0x03] = cap;
  bus.file(0x5A)[0x00] = mpr & 0xFF;
  bus.file(0x5A)[0x01] = mpr >> 8;
  uint16_t l = rev16(lsf);  // the driver reads big endian, then reverses the bits
  bus.file(0x57)[0x00] = l >> 8;
  bus.file(0x57)[0x01] = l & 0xFF;
  bsf_pattern = bsf;
  bus.file(0x3E)[0x27] = sx_col < 0 ? 0xFF : (uint8_t) ~(1 << sx_col);
  bus.file(0x3E)[0x28] = sx_row < 0 ? 0xFF : (uint8_t) ~(1 << sx_row);
  ESP_LOGI("sim", "STATE %s cap=%02X mpr=%03X lsf=%04X bsf=%04X sx=%d,%d", name, cap, mpr, lsf, bsf, sx_row, sx_col);
}
}  // namespace touchsim
