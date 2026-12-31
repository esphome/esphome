#pragma once
#ifdef USE_HOST
#include <gtest/gtest.h>
#include <array>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <vector>

#include "esphome/components/cmt2300a/cmt2300a.h"
#include "esphome/core/application.h"

namespace esphome::cmt2300a::testing {

using Bytes = std::vector<uint8_t>;

class TestPin : public GPIOPin {
 public:
  void setup() override {}
  void pin_mode(gpio::Flags flags) override { this->is_output = (flags & gpio::FLAG_OUTPUT) != 0; }
  gpio::Flags get_flags() const override { return gpio::FLAG_OUTPUT; }
  size_t dump_summary(char *buffer, size_t len) const override { return snprintf(buffer, len, "test"); }
  bool digital_read() override { return this->is_output ? this->level : this->line; }
  void digital_write(bool level) override {
    this->level = level;
    if (this->on_write)
      this->on_write(level);
  }

  bool level{false};
  // What the chip drives
  bool line{false};
  bool is_output{true};
  std::function<void(bool)> on_write;
};

class Recorder : public CMT2300AListener {
 public:
  void on_packet(std::span<const uint8_t> packet, float rssi, float snr) override {
    this->packets.emplace_back(packet.begin(), packet.end());
    this->rssi = rssi;
    if (this->action)
      this->action();
  }
  std::vector<Bytes> packets;
  float rssi{0};
  std::function<void()> action;
};

inline constexpr std::array<uint8_t, CONFIG_SIZE> REGISTERS = [] {
  std::array<uint8_t, CONFIG_SIZE> registers{};
  for (size_t i = 0; i < CONFIG_SIZE; i++)
    registers[i] = 0xA0 ^ i;
  return registers;
}();

/// The parts of a CMT2300A that packets need, connected by its pins.
class RadioHardware {
 public:
  RadioHardware() : radio(REGISTERS.data(), &this->interrupt) {
    this->cs.level = this->fifo_cs.level = true;
    this->cs.on_write = [this](bool high) { this->selected_(high); };
    this->fifo_cs.on_write = [this](bool high) { this->selected_(high); };
    this->clk.on_write = [this](bool high) { this->clocked_(high); };
    this->spi.set_clk(&this->clk);
    this->spi.set_mosi(&this->sdio);
    this->spi.call();
    this->connect_(this->radio.get_register_device(), &this->cs);
    this->connect_(this->radio.get_fifo_device(), &this->fifo_cs);
    this->radio.set_crc_enable(true);
    this->radio.set_pa_power(13);
    this->radio.register_listener(&this->recorder);
  }

  uint8_t &reg(uint8_t address) { return this->regs[address]; }
  /// The sync word of a packet arrives.
  void start_packet(uint8_t rssi_dbm_code) {
    ASSERT_EQ(this->mode, MODE_RX);
    this->regs[REG_RSSI_DBM] = rssi_dbm_code;
    this->regs[REG_INT_FLAGS] |= INT_SYNC_OK;
  }
  /// Its end arrives. With a wrong CRC the chip empties the FIFO.
  void end_packet(const Bytes &fifo_content, bool crc_ok = true) {
    ASSERT_LE(fifo_content.size(), this->regs[REG_PAYLOAD_LENGTH] + 1u) << "longer than the radio accepts";
    if (crc_ok)
      this->fifo.assign(fifo_content.begin(), fifo_content.end());
    this->regs[REG_INT_FLAGS] |= INT_PACKET_DONE | (crc_ok ? INT_CRC_OK : 0);
    this->update_interrupt_();
  }

  TestPin clk, sdio, cs, fifo_cs;
  InternalGPIOPin interrupt;
  spi::SPIComponent spi;
  CMT2300A radio;
  Recorder recorder;
  std::array<uint8_t, 0x80> regs{};
  std::deque<uint8_t> fifo;
  uint8_t mode{MODE_SLEEP};
  // Commands in this mode are ignored
  uint8_t stuck_mode{0};
  bool never_sent{false};
  std::vector<Bytes> sent;
  // The length byte or, for packets of fixed length, one less than the length
  uint8_t sent_length{0};

 protected:
  void connect_(CMT2300ASpiDevice &device, GPIOPin *cs_pin) {
    device.set_spi_parent(&this->spi);
    device.set_cs_pin(cs_pin);
    device.set_three_wire(true);
  }
  void selected_(bool high) {
    EXPECT_TRUE(this->cs.level || this->fifo_cs.level) << "both chip selects are low";
    if (high && !this->fifo_cs_was_high_ && this->bit_ == 8 && this->sdio_written_)
      this->fifo.push_back(this->shift_);
    if (high && !this->cs_was_high_ && this->bit_ == 16 && this->sdio_written_)
      this->write_(this->header_, this->shift_);
    this->cs_was_high_ = this->cs.level;
    this->fifo_cs_was_high_ = this->fifo_cs.level;
    this->bit_ = 0;
    this->shift_ = 0;
    this->reading_ = false;
  }
  void clocked_(bool high) {
    if (this->cs.level && this->fifo_cs.level)
      return;
    if (high) {
      this->sdio_written_ = this->sdio.is_output;
      EXPECT_FALSE(this->reading_ && this->sdio_written_) << "both sides drive the line";
      this->shift_ = this->shift_ << 1 | this->sdio.level;
      if (++this->bit_ == 8 && !this->cs.level) {
        this->header_ = this->shift_;
        this->reading_ = (this->header_ & READ_FLAG) != 0;
      }
      return;
    }
    // The falling edge puts the next bit on the line when the chip is read
    const uint8_t position = this->bit_ % 8;
    if (!this->fifo_cs.level && this->bit_ < 8 && !this->sdio.is_output) {
      if (position == 0) {
        EXPECT_FALSE(this->fifo.empty()) << "read from the empty FIFO";
        this->reply_ = this->fifo.empty() ? 0 : this->fifo.front();
        if (!this->fifo.empty())
          this->fifo.pop_front();
      }
      this->sdio.line = (this->reply_ >> (7 - position)) & 1;
    } else if (this->reading_ && this->bit_ < 16) {
      if (position == 0)
        this->reply_ = this->read_(this->header_ & ~READ_FLAG);
      this->sdio.line = (this->reply_ >> (7 - position)) & 1;
    }
  }
  uint8_t read_(uint8_t address) {
    if (address == REG_MODE_STATUS)
      return (this->regs[address] & ~MODE_MASK) | this->mode;
    return this->regs[address];
  }
  void write_(uint8_t address, uint8_t value) {
    switch (address) {
      case REG_SOFT_RESET:
        this->regs = {};
        this->mode = MODE_SLEEP;
        break;
      case REG_MODE_CONTROL:
        this->command_(value);
        break;
      case REG_INT_CLEAR2:
        EXPECT_EQ(this->mode, MODE_STANDBY);
        this->regs[REG_INT_FLAGS] = 0;
        this->sent_ = false;
        break;
      case REG_FIFO_CLEAR:
        EXPECT_EQ(this->mode, MODE_STANDBY);
        this->fifo.clear();
        break;
      default:
        this->regs[address] = value;
    }
    this->update_interrupt_();
  }
  void command_(uint8_t command) {
    if (this->stuck_mode != 0) {
      this->mode = this->stuck_mode;
      return;
    }
    switch (command) {
      case COMMAND_SLEEP:
        this->mode = MODE_SLEEP;
        break;
      case COMMAND_STANDBY:
        this->mode = MODE_STANDBY;
        break;
      case COMMAND_RX:
        this->mode = MODE_RX;
        break;
      case COMMAND_TX:
        EXPECT_EQ(this->regs[REG_FIFO_CONTROL], FIFO_SPI_WRITE | FIFO_MERGE | FIFO_FOR_TX);
        this->mode = MODE_TX;
        this->sent_length = this->regs[REG_PAYLOAD_LENGTH];
        this->sent.emplace_back(this->fifo.begin(), this->fifo.end());
        this->sent_ = !this->never_sent;
        break;
      default:
        ADD_FAILURE() << "unknown command " << int(command);
    }
  }
  // A pin of the host platform reads its inverted flag
  void update_interrupt_() {
    const uint8_t source = this->regs[REG_INT1_CONTROL];
    this->interrupt.set_inverted(
        (source == INT_SOURCE_PACKET_DONE && (this->regs[REG_INT_FLAGS] & INT_PACKET_DONE) != 0) ||
        (source == INT_SOURCE_TX_DONE && this->sent_));
  }

  uint8_t bit_{0};
  uint8_t shift_{0};
  uint8_t header_{0};
  uint8_t reply_{0};
  bool reading_{false};
  bool sdio_written_{false};
  bool sent_{false};
  bool cs_was_high_{true};
  bool fifo_cs_was_high_{true};
};

/// A radio that stays, as the scheduler keeps its timers after a test.
inline RadioHardware &new_radio() {
  static std::vector<std::unique_ptr<RadioHardware>> radios;
  return *radios.emplace_back(std::make_unique<RadioHardware>());
}

}  // namespace esphome::cmt2300a::testing
#endif  // USE_HOST
