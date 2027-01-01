#pragma once

#include <gtest/gtest.h>

#include <array>
#include <map>
#include <tuple>
#include <utility>
#include <vector>

#include "esphome/components/tas58xx/tas58xx.h"
#include "esphome/core/application.h"

namespace esphome::tas58xx::testing {

static constexpr uint8_t EQ_BOOK = 0xAA;
static constexpr uint8_t DEVICE_CTRL_2 = 0x03;
static constexpr uint8_t DEVICE_CTRL_2_MUTE = 0x08;
static constexpr uint8_t POWER_STATE = 0x68;
static constexpr uint8_t PLAY = 0x03;
static constexpr uint8_t HIZ = 0x02;
static constexpr uint8_t GLOBAL_FAULT1 = 0x71;
static constexpr uint8_t BQ_WR_ERROR = 0x40;
static constexpr uint8_t FAULT_CLEAR = 0x78;
static constexpr uint8_t BQ_WR_CTRL1 = 0x5C;
static constexpr size_t BIQUAD_BYTES = 20;

// The chip's books and pages: register 0x00 selects the page in every book, 0x7F on page 0 selects the book. The
// register pointer moves on after every byte. EQ bytes are stored per complete biquad, from the address of its first
// byte. Writes can be made to fail or to take time.
class DspBus final : public i2c::I2CBus {
 public:
  using Key = std::tuple<uint8_t, uint8_t, uint8_t>;  // book, page, register
  struct Write {
    uint8_t book;
    uint8_t page;
    uint8_t reg;
    std::vector<uint8_t> bytes;
  };

  i2c::ErrorCode write_readv(uint8_t, const uint8_t *data, size_t size, uint8_t *out, size_t out_size) override {
    if (size == 0)
      return i2c::ERROR_OK;
    uint8_t reg = data[0];
    if (size > 1 && this->fails_(reg))
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    // One page select to this page within the EQ book fails
    if (size == 2 && reg == 0x00 && this->book == EQ_BOOK && this->fail_eq_page_select != 0 &&
        data[1] == this->fail_eq_page_select) {
      this->fail_eq_page_select = 0;
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    // The next selects of the control book fail
    if (size == 2 && reg == 0x7F && this->fail_control_selects > 0 && data[1] == 0) {
      this->fail_control_selects--;
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    // The next select of the EQ book fails once
    if (size == 2 && reg == 0x7F && this->fail_eq_book_select && data[1] == EQ_BOOK) {
      this->fail_eq_book_select = false;
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    if (out_size != 0) {
      if (this->fail_reads || this->reads_left == 0)
        return i2c::ERROR_NOT_ACKNOWLEDGED;
      if (this->reads_left > 0)
        this->reads_left--;
    }
    if (size > 1 && reg_written(reg)) {
      this->writes.push_back({this->book, this->page, reg, std::vector<uint8_t>(data + 1, data + size)});
    }
    for (size_t i = 1; i < size; i++, reg++) {
      if (reg == 0x00) {
        this->page = data[i];
      } else if (reg == 0x7F && this->page == 0) {
        this->book = data[i];
      } else if (this->book == EQ_BOOK) {
        this->biquad_bytes_.emplace_back(Key{this->book, this->page, reg}, data[i]);
        if (this->biquad_bytes_.size() == BIQUAD_BYTES)
          this->store_biquad_();
      } else {
        this->memory[{this->book, this->page, reg}] = data[i];
      }
    }
    if (size == 2 && this->book == 0 && this->page == 0 && data[0] == BQ_WR_CTRL1 && data[1] == 1)
      this->biquad_bytes_.clear();
    // BQ_WR_ERROR tells whether the most recent EQ data write failed in the DSP
    if (size > 1 && this->book == EQ_BOOK && reg_written(data[0])) {
      uint8_t &global_fault1 = this->memory[{0, 0, GLOBAL_FAULT1}];
      global_fault1 &= ~BQ_WR_ERROR;
      if (this->bq_wr_errors > 0) {
        this->bq_wr_errors--;
        global_fault1 |= BQ_WR_ERROR;
      }
    }
    // The fault clear resets the fault registers
    if (size > 1 && this->book == 0 && this->page == 0 && data[0] == FAULT_CLEAR && (data[1] & 0x80)) {
      for (uint8_t fault_reg = 0x70; fault_reg <= 0x73; fault_reg++)
        this->memory[{0, 0, fault_reg}] = 0;
    }
    for (size_t i = 0; i < out_size; i++, reg++)
      out[i] = reg == POWER_STATE && this->book == 0 && this->page == 0 ? this->power_state
                                                                        : this->at(this->book, this->page, reg);
    return i2c::ERROR_OK;
  }

  uint8_t at(uint8_t book, uint8_t page, uint8_t reg) { return this->memory[{book, page, reg}]; }
  bool chip_muted() { return this->at(0, 0, DEVICE_CTRL_2) & DEVICE_CTRL_2_MUTE; }
  size_t eq_writes() const {
    size_t count = 0;
    for (const auto &write : this->writes)
      count += write.book == EQ_BOOK;
    return count;
  }

  std::map<Key, uint8_t> memory;
  std::vector<Write> writes;  // Data writes, not page or book selects
  uint8_t book{0};
  uint8_t page{0};
  uint8_t power_state{PLAY};
  int eq_writes_left{-1};  // Data writes in the EQ book that succeed before the rest fail; -1 for all
  bool fail_eq_control{false};
  bool fail_device_ctrl_2{false};
  bool fail_mixer{false};
  uint8_t fail_eq_page_select{0};   // Page in the EQ book whose next select fails once; 0 for none
  bool fail_eq_book_select{false};  // The next select of the EQ book fails once
  int fail_control_selects{0};      // Selects of the control book that fail
  bool fail_first_coef{false};
  int reads_left{-1};  // Reads that succeed before the rest fail; -1 for all
  bool fail_reads{false};
  int bq_wr_errors{0};  // EQ data writes that set BQ_WR_ERROR

 protected:
  void store_biquad_() {
    auto [book, page, reg] = this->biquad_bytes_.front().first;
    for (const auto &byte : this->biquad_bytes_) {
      this->memory[{book, page, reg}] = byte.second;
      if (++reg == 0x80) {
        page++;
        reg = 0x08;
      }
    }
    this->biquad_bytes_.clear();
  }
  // A data register, not the page or book select
  static bool reg_written(uint8_t reg) { return reg != 0x00 && reg != 0x7F; }
  bool fails_(uint8_t reg) {
    if (reg == 0x00 || reg == 0x7F)
      return false;
    if (this->book == EQ_BOOK) {
      if (this->eq_writes_left == 0)
        return true;
      if (this->eq_writes_left > 0)
        this->eq_writes_left--;
    }
    const bool control = (this->book == 0 && this->page == 0 && reg == 0x66) ||
                         (this->book == 0x8C && this->page == 0x0B && reg == 0x28);
    const bool ctrl_2 = this->book == 0 && this->page == 0 && reg == DEVICE_CTRL_2;
    const bool mixer = this->book == 0x8C && this->page == 0x29 && reg == 0x18;
    const bool first_coef = this->book == 0 && this->page == 0 && reg == BQ_WR_CTRL1;
    return (first_coef && this->fail_first_coef) || (control && this->fail_eq_control) ||
           (ctrl_2 && this->fail_device_ctrl_2) || (mixer && this->fail_mixer);
  }

  std::vector<std::pair<Key, uint8_t>> biquad_bytes_;  // Of a biquad that is not complete yet
};

// The 20 bytes in DSP memory from book 0xAA, page, register, continuing at 0x08 of the next page past 0x7F
inline std::array<uint8_t, 20> biquad_at(DspBus &bus, uint8_t page, uint8_t reg) {
  std::array<uint8_t, 20> bytes{};
  for (auto &byte : bytes) {
    if (reg == 0x80) {
      page++;
      reg = 0x08;
    }
    byte = bus.at(EQ_BOOK, page, reg++);
  }
  return bytes;
}

class TestTAS58xx final : public TAS58xx {
 public:
  explicit TestTAS58xx(const ModelInfo *model) : TAS58xx(model) {}
  // Add a row to the table that codegen writes
  void add_raw_biquad(uint8_t left_bq, uint8_t right_bq, const std::array<uint32_t, 5> &words, bool always_on = true) {
    this->biquads_[this->biquad_count_++] = RawBiquad{words, {left_bq, right_bq}, always_on};
    this->set_raw_biquads({this->biquads_.data(), this->biquad_count_});
  }
  bool eq_force_mute() const { return this->eq_force_mute_; }
  bool eq_pending() const { return this->eq_pending_(); }
  bool write_dsp_bytes(uint8_t book, uint8_t page, uint8_t reg, const uint8_t *data, uint8_t length) {
    return this->write_dsp_bytes_(book, page, reg, data, length);
  }
  bool init() { return this->init_(); }
  uint8_t mute_ramp_ms() { return this->mute_ramp_ms_(); }

 protected:
  std::array<RawBiquad, 2 * TAS58XX_BIQUADS_PER_CHANNEL> biquads_{};
  size_t biquad_count_{0};
};

// An amplifier on a DspBus, set up and with its clocks running
struct Amp {
  explicit Amp(const ModelInfo *model) : amp(model) {
    this->amp.set_i2c_bus(&this->bus);
    this->amp.set_i2c_address(0x2D);
  }
  // setup() as the application runs it
  void setup() {
    this->amp.call();
    this->bus.writes.clear();
  }
  // One main loop pass: loop() runs unless the component disabled it
  void loop() {
    LoopBlockingGuard guard(nullptr, nullptr, millis() + this->clock_ahead_ms);
    this->amp.call();
  }
  // Loop passes, 1 ms apart, until the loop disables itself; returns the number of passes
  int loop_until_idle(int limit = 100) {
    int passes = 0;
    while (!this->amp.is_idle() && passes < limit) {
      this->loop();
      passes++;
      delay(1);
    }
    EXPECT_LT(passes, limit) << "the loop never went idle";
    return passes;
  }

  DspBus bus;
  uint32_t clock_ahead_ms{0};  // Loop clock this far ahead of millis(), to pass a wait without sleeping
  TestTAS58xx amp;
};

}  // namespace esphome::tas58xx::testing
