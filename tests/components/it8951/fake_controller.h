#pragma once

#include <gtest/gtest.h>

#include <cstdint>
#include <map>
#include <vector>

#include "esphome/components/it8951/it8951.h"
#include "esphome/components/spi/spi.h"
#include "esphome/core/hal.h"

namespace esphome::it8951::testing {

/// HW_RDY of the fake controller: low (busy) for the next `busy_reads` reads, each read using one up, or while `stuck`.
class FakeBusyPin : public GPIOPin {
 public:
  void setup() override {}
  void pin_mode(gpio::Flags flags) override {}
  gpio::Flags get_flags() const override { return gpio::Flags::FLAG_NONE; }
  bool digital_read() override {
    if (this->stuck)
      return false;
    if (this->busy_reads > 0) {
      this->busy_reads--;
      return false;
    }
    return true;
  }
  void digital_write(bool value) override {}
  size_t dump_summary(char *buffer, size_t len) const override { return snprintf(buffer, len, "busy"); }
  bool ready() const { return !this->stuck && this->busy_reads == 0; }

  uint32_t busy_reads{0};
  bool stuck{false};
};

/// Reset pin that counts how often it was driven low.
class FakeResetPin : public GPIOPin {
 public:
  void setup() override {}
  void pin_mode(gpio::Flags flags) override {}
  gpio::Flags get_flags() const override { return gpio::Flags::FLAG_NONE; }
  bool digital_read() override { return this->level; }
  void digital_write(bool value) override {
    if (!value && this->level)
      this->resets++;
    this->level = value;
  }
  size_t dump_summary(char *buffer, size_t len) const override { return snprintf(buffer, len, "reset"); }

  int resets{0};
  bool level{true};
};

/// A display command as the controller received it, with the 1bpp registers as they were when it started.
struct DisplayCommand {
  uint16_t x, y, w, h, mode;
  uint16_t up1sr;
  uint16_t bgvr;
};

/// A load into image memory: its LD_IMG_AREA arguments and the pixel bytes that followed.
struct Load {
  uint16_t format, x, y, w, h;
  size_t bytes;
  bool during_waveform;  // started while a waveform could still be reading image memory
};

/// SPI side of a fake IT8951. It decodes the preamble protocol, keeps registers, answers DevInfo and LUTAFSR, and
/// records what reached it. HW_RDY drops for a few reads after every transaction, as the controller works, so a
/// transaction that does not wait for it first is counted in `busy_violations`.
class FakeController : public spi::SPIDelegate {
 public:
  FakeController(FakeBusyPin *busy, uint16_t width, uint16_t height) : busy_(busy), width_(width), height_(height) {
    // What the E1003 reads in grayscale mode
    this->regs[UP1SR + 2] = 0x0020;
    this->regs[BGVR] = 0x0000;
  }

  void begin_transaction() override {
    if (!this->busy_->ready())
      this->busy_violations++;
    this->words_.clear();
    this->data_bytes_ = 0;
  }
  void end_transaction() override {
    this->finish_();
    this->busy_->busy_reads = this->busy_after_transaction;
  }
  void write16(uint16_t data) override { this->words_.push_back(data); }
  void write_array(const uint8_t *ptr, size_t length) override { this->data_bytes_ += length; }
  uint8_t transfer(uint8_t data) override {
    return this->read_pos_ < this->read_data_.size() ? this->read_data_[this->read_pos_++] : 0;
  }

  // A waveform reads LUTAFSR as 0 for this many reads after its display command, then non-zero for waveform_reads
  uint16_t zero_reads_before_start{0};
  uint16_t waveform_reads{3};
  uint32_t busy_after_transaction{2};

  std::map<uint16_t, uint16_t> regs;
  std::vector<uint16_t> commands;
  std::vector<std::pair<uint16_t, uint16_t>> reg_writes;
  std::vector<DisplayCommand> displays;
  std::vector<Load> loads;
  std::vector<uint16_t> vcom_words;
  int busy_violations{0};
  int lutafsr_reads{0};
  int reads_while_asleep{0};
  bool asleep{false};

  bool waveform_running() const { return this->zero_left_ > 0 || this->busy_left_ > 0; }

 protected:
  void prepare_read_(std::initializer_list<uint16_t> words) {
    this->read_data_.clear();
    this->read_pos_ = 0;
    for (uint16_t word : words) {
      this->read_data_.push_back(word >> 8);
      this->read_data_.push_back(word & 0xFF);
    }
  }

  uint16_t read_lutafsr_() {
    this->lutafsr_reads++;
    if (this->zero_left_ > 0) {
      this->zero_left_--;
      return 0;
    }
    if (this->busy_left_ > 0) {
      this->busy_left_--;
      return 1;
    }
    return 0;
  }

  void finish_() {
    if (this->words_.empty())
      return;
    const uint16_t preamble = this->words_[0];
    if (preamble == PACKET_TYPE_CMD && this->words_.size() == 2) {
      this->command_(this->words_[1]);
    } else if (preamble == PACKET_TYPE_WRITE) {
      this->write_(std::vector<uint16_t>(this->words_.begin() + 1, this->words_.end()));
    }
  }

  void command_(uint16_t cmd) {
    this->commands.push_back(cmd);
    this->last_command_ = cmd;
    switch (cmd) {
      case TCON_SYS_RUN:
        this->asleep = false;
        break;
      case TCON_SLEEP:
        this->asleep = true;
        break;
      case TCON_LD_IMG_END:
        this->loading_ = false;
        break;
      case I80_CMD_GET_DEV_INFO:
        this->prepare_read_(
            {this->width_, this->height_, 0x1234, 0x0012, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
        break;
      default:
        break;
    }
  }

  void write_(const std::vector<uint16_t> &args) {
    if (this->loading_ && args.empty()) {
      this->loads.back().bytes += this->data_bytes_;
      return;
    }
    switch (this->last_command_) {
      case TCON_REG_WR:
        ASSERT_EQ(args.size(), 2u);
        this->regs[args[0]] = args[1];
        this->reg_writes.emplace_back(args[0], args[1]);
        break;
      case TCON_REG_RD:
        ASSERT_EQ(args.size(), 1u);
        if (this->asleep)
          this->reads_while_asleep++;
        this->prepare_read_({args[0] == LUTAFSR ? this->read_lutafsr_() : this->regs[args[0]]});
        break;
      case TCON_LD_IMG_AREA:
        ASSERT_EQ(args.size(), 5u);
        this->loads.push_back({args[0], args[1], args[2], args[3], args[4], 0, this->waveform_running()});
        this->loading_ = true;
        break;
      case I80_CMD_DPY_BUF_AREA:
      case I80_CMD_DPY_AREA:
        ASSERT_GE(args.size(), 5u);
        this->displays.push_back(
            {args[0], args[1], args[2], args[3], args[4], this->regs[UP1SR + 2], this->regs[BGVR]});
        this->zero_left_ = this->zero_reads_before_start;
        this->busy_left_ = this->waveform_reads;
        break;
      case I80_CMD_VCOM:
        this->vcom_words.push_back(args[0]);
        break;
      default:
        break;
    }
  }

  FakeBusyPin *busy_;
  uint16_t width_;
  uint16_t height_;
  std::vector<uint16_t> words_;
  size_t data_bytes_{0};
  std::vector<uint8_t> read_data_;
  size_t read_pos_{0};
  uint16_t last_command_{0};
  uint16_t zero_left_{0};
  uint16_t busy_left_{0};
  bool loading_{false};
};

/// The shared controller state machine with a minimal leaf: `direct` behaves as the direct-draw class (nothing to
/// stream, waits for each waveform), otherwise as the buffered class (streams a blank row per line).
class TestDisplay : public IT8951Display {
 public:
  TestDisplay(uint16_t width, uint16_t height, bool direct)
      : IT8951Display("test", width, height), direct_(direct), row_(width, 0) {}

  void install(FakeController *controller, FakeBusyPin *busy, FakeResetPin *reset) {
    this->delegate_ = controller;
    this->set_busy_pin(busy);
    this->set_reset_pin(reset);
    this->set_full_update_every(30);
  }
  // setup() without the SPI bus
  void start() {
    this->reset_dirty_region_();
    this->begin_reset_(this->now);
  }
  // Runs the state machine on a simulated clock, 1 ms a pass, until it goes idle; false if it never does. Like the
  // core, it stops calling a failed component.
  bool run_until_idle(uint32_t limit_ms = 30000) {
    const uint32_t end = this->now + limit_ms;
    while (this->now < end && !this->is_failed()) {
      this->run_(this->now);
      if (this->step_ == Step::STEP_IDLE && this->is_idle())
        return true;
      this->now++;
    }
    return false;
  }
  void run_for(uint32_t ms) {
    for (const uint32_t end = this->now + ms; this->now < end && !this->is_failed(); this->now++)
      this->run_(this->now);
  }
  void draw(uint16_t x, uint16_t y, uint16_t w, uint16_t h) { this->expand_dirty_region_(x, y, x + w, y + h); }
  // Loads a rectangle from on_idle(), as the direct-draw class does with a fill asked for during an update
  void load_when_idle() {
    this->idle_load_ = true;
    this->enable_loop();
  }
  bool load(uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
    return this->load_rows_(x, y, w, h, [this](uint16_t /*row*/) { return this->row_.data(); });
  }
  void draw_pixel_at(int /*x*/, int /*y*/, Color /*color*/) override {}
  Step step() const { return this->step_; }
  bool initialised() const { return this->initialised_; }

  int initialised_calls{0};
  uint32_t now{1000};

 protected:
  bool needs_transfer() const override { return !this->direct_; }
  const uint8_t *transfer_row_data(uint16_t /*row*/) const override { return this->row_.data(); }
  bool waits_for_waveform() const override { return this->direct_; }
  void on_initialised() override { this->initialised_calls++; }
  bool on_idle() override {
    if (!this->idle_load_)
      return true;
    this->idle_load_ = false;
    return this->load(0, 0, 16, 8);
  }

  bool direct_;
  bool idle_load_{false};
  std::vector<uint8_t> row_;
};

}  // namespace esphome::it8951::testing
