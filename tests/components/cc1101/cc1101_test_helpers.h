#pragma once
#ifdef USE_HOST
#include <gtest/gtest.h>
#include <array>
#include <cstdio>
#include <deque>
#include <functional>
#include <vector>

#include "esphome/components/cc1101/cc1101.h"
#include "esphome/core/application.h"

namespace esphome::cc1101::testing {

using Bytes = std::vector<uint8_t>;

class TestPin : public GPIOPin {
 public:
  void setup() override {}
  void pin_mode(gpio::Flags flags) override {}
  gpio::Flags get_flags() const override { return gpio::FLAG_NONE; }
  size_t dump_summary(char *buffer, size_t len) const override { return snprintf(buffer, len, "test"); }
  bool digital_read() override { return this->on_read ? this->on_read() : this->level; }
  void digital_write(bool level) override {
    this->level = level;
    if (this->on_write)
      this->on_write(level);
  }

  bool level{false};
  std::function<bool()> on_read;
  std::function<void(bool)> on_write;
};

/// The parts of a CC1101 that packets need, behind the real software SPI bus and set up for packets of varying length.
class RadioHardware {
 public:
  RadioHardware() {
    this->cs.level = true;
    this->cs.on_write = [this](bool high) {
      this->selected_ = !high;
      if (!high && this->state == State::SLEEP)
        this->state = State::IDLE;
      this->header_ = this->bit_ = 0;
      this->has_header_ = false;
    };
    this->miso.on_read = [this]() {
      EXPECT_TRUE(this->selected_);
      if (this->bit_ == 0)
        this->reply_ = this->has_header_ && (this->header_ & BUS_READ) != 0 ? this->read_(this->header_ & 0x3F) : 0;
      const bool bit = (this->reply_ >> (7 - this->bit_)) & 1;
      this->byte_ = this->byte_ << 1 | this->mosi.level;
      if (++this->bit_ == 8) {
        this->bit_ = 0;
        this->byte_done_(this->byte_);
      }
      return bit;
    };
    this->spi.set_clk(&this->clk);
    this->spi.set_mosi(&this->mosi);
    this->spi.set_miso(&this->miso);
    this->spi.call();
    this->radio.set_spi_parent(&this->spi);
    this->radio.set_cs_pin(&this->cs);
    this->radio.set_gdo0_pin(&this->gdo0);
    this->radio.set_crc_enable(true);
    this->radio.set_packet_length(0);
    this->radio.set_packet_mode(true);
  }
  ~RadioHardware() {
    App.scheduler.call(millis());  // What setup() deferred needs the radio
    this->radio.spi_teardown();
  }

  /// The sync word of a packet arrives.
  void start_packet() {
    ASSERT_EQ(this->state, State::RX);
    this->sfd = true;
  }
  /// Its end arrives, after which the chip is idle.
  void end_packet(const Bytes &packet) {
    ASSERT_TRUE(this->sfd);
    this->sfd = false;
    this->rx_fifo.push_back(packet.size());
    this->rx_fifo.insert(this->rx_fifo.end(), packet.begin(), packet.end());
    this->state = State::IDLE;
    this->update_gdo0_();
  }
  /// As configured by the driver: high from the end of a packet until the FIFO is empty.
  bool gdo0_level() const {
    return (this->regs[static_cast<uint8_t>(Register::IOCFG0)] & 0x3F) == 0x01 && !this->sfd && !this->rx_fifo.empty();
  }

  CC1101Component radio;
  spi::SPIComponent spi;
  TestPin cs, clk, mosi, miso;
  InternalGPIOPin gdo0;
  std::array<uint8_t, 64> regs{};
  State state{State::IDLE};
  bool sfd{false};
  uint32_t send_time{0};
  std::deque<uint8_t> rx_fifo;
  Bytes tx_fifo;
  std::vector<Bytes> sent;

 protected:
  uint8_t read_(uint8_t address) {
    switch (static_cast<Register>(address)) {
      case Register::VERSION:
        return 0x14;
      case Register::LQI:
        return STATUS_CRC_OK_MASK | 0x20;
      case Register::RSSI:
        return 0x20;  // -58 dBm
      case Register::MARCSTATE:
        if (this->state == State::TX && millis() - this->send_start_ >= this->send_time)
          this->state = State::IDLE;
        return static_cast<uint8_t>(this->state);
      case Register::PKTSTATUS:
        return this->sfd << 3 | this->gdo0_level();
      case Register::RXBYTES:
        return this->rx_fifo.size();
      case Register::FIFO: {
        if (this->rx_fifo.empty()) {
          ADD_FAILURE() << "read from the empty FIFO";
          return 0;
        }
        const uint8_t value = this->rx_fifo.front();
        this->rx_fifo.pop_front();
        this->update_gdo0_();
        return value;
      }
      default:
        return this->regs[address];
    }
  }
  void byte_done_(uint8_t value) {
    if (!this->has_header_) {
      this->header_ = value;
      this->has_header_ = true;
      const uint8_t address = value & 0x3F;
      if ((value & (BUS_READ | BUS_BURST)) == 0 && address >= static_cast<uint8_t>(Command::RES) &&
          address <= static_cast<uint8_t>(Command::NOP))
        this->strobe_(static_cast<Command>(address));
      return;
    }
    if ((this->header_ & BUS_READ) != 0)
      return;
    const uint8_t address = this->header_ & 0x3F;
    if (address == static_cast<uint8_t>(Register::FIFO)) {
      this->tx_fifo.push_back(value);
    } else {
      this->regs[address] = value;
    }
  }
  void strobe_(Command command) {
    switch (command) {
      case Command::RES:
      case Command::IDLE:
        if (this->state == State::TXFIFO_UNDERFLOW)
          break;
        this->state = State::IDLE;
        this->sfd = false;  // A packet that was arriving is lost
        break;
      case Command::RX:
        if (this->state == State::TXFIFO_UNDERFLOW)
          break;
        this->state = State::RX;
        break;
      case Command::FSTXON:
        this->state = State::FSTXON;
        break;
      case Command::TX: {
        const uint8_t fixed = this->regs[static_cast<uint8_t>(Register::PKTLEN)];
        const bool is_variable = (this->regs[static_cast<uint8_t>(Register::PKTCTRL0)] & 0x03) == 1;
        this->state = !is_variable && this->tx_fifo.size() < fixed ? State::TXFIFO_UNDERFLOW : State::TX;
        this->send_start_ = millis();
        this->sent.push_back(this->tx_fifo);
        this->tx_fifo.clear();
        break;
      }
      case Command::FRX:
        this->rx_fifo.clear();
        this->update_gdo0_();
        break;
      case Command::FTX:
        this->tx_fifo.clear();
        if (this->state == State::TXFIFO_UNDERFLOW)
          this->state = State::IDLE;
        break;
      case Command::PWD:
        this->state = State::SLEEP;
        break;
      default:
        break;
    }
  }

  // A pin of the host platform reads its inverted flag
  void update_gdo0_() { this->gdo0.set_inverted(this->gdo0_level()); }

  uint32_t send_start_{0};
  uint8_t header_{0};
  uint8_t bit_{0};
  uint8_t byte_{0};
  uint8_t reply_{0};
  bool selected_{false};
  bool has_header_{false};
};

}  // namespace esphome::cc1101::testing
#endif  // USE_HOST
