#pragma once
#ifdef USE_HOST
#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include "esphome/components/cmt2300a/cmt2300a.h"
#include "esphome/core/application.h"

namespace esphome::cmt2300a::testing {

using enum CMT2300AError;
using Bytes = std::vector<uint8_t>;
using Packets = std::vector<Bytes>;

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

struct Recorder {
  void on_packet(ByteView packet, float rssi) {
    this->packets.emplace_back(packet.begin(), packet.end());
    this->rssi = rssi;
    if (this->action)
      this->action();
  }
  Packets packets;
  float rssi{0};
  std::function<void()> action;
};

inline constexpr std::array<uint8_t, CONFIG_SIZE> REGISTERS = [] {
  std::array<uint8_t, CONFIG_SIZE> registers{};
  for (size_t i = 0; i < CONFIG_SIZE; i++)
    registers[i] = 0xA0 ^ i;
  return registers;
}();

/// The parts of a CMT2300A that packets need: its registers, its modes, its FIFO and its interrupt output.
class Chip {
 public:
  Chip() { this->interrupt.set_pin(27); }

  // What happens to the radio

  /// The sync word of a packet arrives. The number of the register is from the datasheet, see update_interrupt_().
  void start_packet(uint8_t rssi_dbm_code) {
    ASSERT_EQ(this->mode, MODE_RX);
    this->regs[0x70] = rssi_dbm_code;
    this->set_flags_(INT_SYNC_OK);
  }
  /// Its end arrives. Packets queue up in the FIFO, and one with a wrong CRC empties it, but clears no flag.
  void end_packet(const Bytes &fifo_content, bool crc_ok = true) {
    if (crc_ok) {
      this->fifo.insert(this->fifo.end(), fifo_content.begin(), fifo_content.end());
    } else {
      this->fifo.clear();
    }
    this->set_flags_(INT_PACKET_DONE | (crc_ok ? INT_CRC_OK : 0));
    this->update_interrupt_();
  }
  void packet_arrives(const Bytes &fifo_content, bool crc_ok = true) {
    this->start_packet(68);
    this->end_packet(fifo_content, crc_ok);
  }
  /// As after a drop of its supply.
  void reset() {
    this->regs = {};
    this->fifo.clear();
    this->mode = MODE_SLEEP;
    this->tx_done_ = false;
    this->update_interrupt_();
  }

  // What the driver does over the bus

  uint8_t read_register(uint8_t address) {
    if (address == REG_MODE_STATUS) {
      const uint8_t status = (this->regs[address] & ~MODE_MASK) | this->mode;
      if (this->mode == MODE_TX && !this->never_sent)
        this->finish_send_();
      return status;
    }
    if (address == 0x6E)
      return this->fifo.empty() ? 0 : 0x20;
    return this->regs[address];
  }
  void write_register(uint8_t address, uint8_t value) {
    if (address == this->broken_register)
      return;
    switch (address) {
      case REG_SOFT_RESET:
        this->reset();
        break;
      case REG_MODE_CONTROL:
        this->command_(value);
        break;
      case REG_INT_CLEAR2:
        EXPECT_EQ(this->mode, MODE_STANDBY);
        this->regs[REG_INT_FLAGS] = 0;
        this->tx_done_ = false;
        break;
      case REG_FIFO_CLEAR:
        EXPECT_EQ(this->mode, MODE_STANDBY);
        this->fifo.clear();
        break;
      default:
        if (address == 0x66)
          this->int1_controls.push_back(value);
        if (address == 0x67)
          this->int2_controls.push_back(value);
        this->regs[address] = value;
    }
    this->update_interrupt_();
  }
  uint8_t read_fifo() {
    this->read_outside_standby |= this->mode != MODE_STANDBY;
    if (this->fifo.empty()) {
      ADD_FAILURE() << "read from the empty FIFO";
      return 0;
    }
    const uint8_t value = this->fifo.front();
    this->fifo.pop_front();
    return value;
  }
  void write_fifo(uint8_t value) { this->fifo.push_back(value); }

  uint8_t &reg(uint8_t address) { return this->regs[address]; }

  std::array<uint8_t, 0x80> regs{};
  std::deque<uint8_t> fifo;
  uint8_t mode{MODE_SLEEP};
  InternalGPIOPin interrupt;
  // Every packet sent, as it was in the FIFO
  Packets sent;
  // The length byte or, for packets of fixed length, one less than the length
  uint8_t sent_length{0};
  // All values written to registers 0x66 and 0x67
  Bytes int1_controls, int2_controls;
  // The FIFO was read in a mode in which the next packet can change it
  bool read_outside_standby{false};

  // Faults and wiring

  // Every command leads to this mode, unless it is 0
  uint8_t stuck_mode{0};
  // Writes to this register are lost
  int broken_register{-1};
  bool interrupt_connected{true};
  // The output of the radio that the driver's pin is connected to: 2 or 3
  uint8_t interrupt_gpio{3};
  bool never_sent{false};
  // Arrives while the radio leaves receive mode
  Bytes arrives_last;
  // The packet has been sent before the mode is read
  bool sends_at_once{false};

 protected:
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
        if (!this->arrives_last.empty())
          this->packet_arrives(std::exchange(this->arrives_last, {}));
        this->mode = MODE_STANDBY;
        break;
      case COMMAND_RX:
        EXPECT_EQ(this->regs[REG_FIFO_CONTROL], FIFO_MERGE);
        this->mode = MODE_RX;
        break;
      case COMMAND_TX:
        this->start_send_();
        break;
      default:
        ADD_FAILURE() << "unknown command " << int(command);
    }
  }
  void start_send_() {
    EXPECT_EQ(this->regs[REG_FIFO_CONTROL], FIFO_SPI_WRITE | FIFO_MERGE | FIFO_FOR_TX);
    this->mode = MODE_TX;
    this->sent_length = this->regs[REG_PAYLOAD_LENGTH];
    this->sent.emplace_back(this->fifo.begin(), this->fifo.end());
    if (this->sends_at_once)
      this->finish_send_();
  }
  void finish_send_() {
    this->mode = MODE_STANDBY;
    this->fifo.clear();
    this->tx_done_ = (this->regs[REG_INT_ENABLE] & INT_ENABLE_TX_DONE) != 0;
    this->update_interrupt_();
  }
  // Only enabled flags are ever set
  void set_flags_(uint8_t flags) { this->regs[REG_INT_FLAGS] |= flags & this->regs[REG_INT_ENABLE]; }
  // Follows the datasheet, not the constants of the driver, so that a wrong constant is noticed
  void update_interrupt_() {
    // Register 0x65 selects what the outputs carry: 0 for INT1 on GPIO2, 2 for INT2 on GPIO3
    const bool gpio2 = this->interrupt_gpio == 2;
    const bool selected = gpio2 ? (this->regs[0x65] >> 2 & 3) == 0 : (this->regs[0x65] >> 4 & 3) == 2;
    // Registers 0x66 and 0x67 select the source of INT1 and INT2, and 0x66 the polarity of both
    const uint8_t source = this->regs[gpio2 ? 0x66 : 0x67] & 0x1F;
    const bool active_low = (this->regs[0x66] & 0x20) != 0;
    // A pin of the host platform reads its inverted flag
    this->interrupt.set_inverted(this->interrupt_connected && selected && this->is_active_(source) != active_low);
  }
  bool is_active_(uint8_t interrupt_source) const {
    switch (interrupt_source) {
      case 0x00:
        return this->mode == MODE_RX;
      case 0x0A:
        return this->tx_done_;
      case 0x19:
        return (this->regs[REG_INT_FLAGS] & INT_PACKET_DONE) != 0;
      default:
        return false;
    }
  }

  bool tx_done_{false};
};

/// The chip's end of the bus: it takes bytes from the data line and answers on the same line.
class BusPort {
 public:
  explicit BusPort(Chip &chip) : chip_(chip) {
    this->cs.level = this->fifo_cs.level = true;
    this->cs.on_write = this->fifo_cs.on_write = [this](bool high) { this->chip_select_changed_(); };
    this->clk.on_write = [this](bool high) { high ? this->take_bit_() : this->give_bit_(); };
  }

  TestPin clk, sdio, cs, fifo_cs;

 protected:
  enum class Access : uint8_t { NONE, REGISTER, FIFO };

  // What the driver wrote takes effect at the end of the access
  void chip_select_changed_() {
    EXPECT_TRUE(this->cs.level || this->fifo_cs.level) << "both chip selects are low";
    if (this->driver_wrote_ && this->access_ == Access::REGISTER && this->bits_ == 16) {
      this->chip_.write_register(this->header_, this->byte_);
    } else if (this->driver_wrote_ && this->access_ == Access::FIFO && this->bits_ == 8) {
      this->chip_.write_fifo(this->byte_);
    }
    this->access_ = !this->cs.level ? Access::REGISTER : !this->fifo_cs.level ? Access::FIFO : Access::NONE;
    this->bits_ = 0;
  }
  // On the rising edge of the clock
  void take_bit_() {
    if (this->access_ == Access::NONE)
      return;
    this->driver_wrote_ = this->sdio.is_output;
    EXPECT_FALSE(this->reads_register_() && this->driver_wrote_) << "both sides drive the line";
    this->byte_ = this->byte_ << 1 | this->sdio.level;
    if (++this->bits_ == 8)
      this->header_ = this->byte_;
  }
  // On the falling edge of the clock
  void give_bit_() {
    const bool reads_fifo = this->access_ == Access::FIFO && this->bits_ < 8 && !this->sdio.is_output;
    if (!reads_fifo && !this->reads_register_())
      return;
    const uint8_t position = this->bits_ % 8;
    if (position == 0)
      this->reply_ = reads_fifo ? this->chip_.read_fifo() : this->chip_.read_register(this->header_ & ~READ_FLAG);
    this->sdio.line = (this->reply_ >> (7 - position)) & 1;
  }
  // The second byte of an access whose first one asks for a register
  bool reads_register_() const {
    return this->access_ == Access::REGISTER && this->bits_ >= 8 && this->bits_ < 16 &&
           (this->header_ & READ_FLAG) != 0;
  }

  Chip &chip_;
  Access access_{Access::NONE};
  uint8_t bits_{0};
  // The bits taken last, the first byte of the access, and the byte that is given
  uint8_t byte_{0};
  uint8_t header_{0};
  uint8_t reply_{0};
  bool driver_wrote_{false};
};

/// A chip that is wired to its driver.
class RadioHardware : public Chip {
 public:
  RadioHardware() : radio(REGISTERS.data(), &this->interrupt) {
    this->spi.set_clk(&this->port.clk);
    this->spi.set_mosi(&this->port.sdio);
    this->spi.call();
    this->connect_(this->radio.get_register_device(), &this->port.cs);
    this->connect_(this->radio.get_fifo_device(), &this->port.fifo_cs);
    this->radio.set_crc_enable(true);
    this->radio.set_pa_power(13);
    this->radio.add_on_packet_callback([this](ByteView packet, float rssi, float snr) {
      EXPECT_TRUE(std::isnan(snr));
      this->recorder.on_packet(packet, rssi);
    });
  }

  /// A packet arrives and the driver reads it.
  void receive(const Bytes &fifo_content, bool crc_ok = true) {
    this->packet_arrives(fifo_content, crc_ok);
    this->radio.loop();
  }
  bool has_the_registers() const { return std::equal(REGISTERS.begin(), REGISTERS.end(), this->regs.begin()); }

  BusPort port{*this};
  spi::SPIComponent spi;
  CMT2300A radio;
  Recorder recorder;

 protected:
  void connect_(CMT2300ASpiDevice &device, GPIOPin *cs_pin) {
    device.set_spi_parent(&this->spi);
    device.set_cs_pin(cs_pin);
    device.set_three_wire(true);
  }
};

/// A radio that stays, as the scheduler keeps its timers after a test.
inline RadioHardware &new_radio() {
  static std::vector<std::unique_ptr<RadioHardware>> radios;
  return *radios.emplace_back(std::make_unique<RadioHardware>());
}

}  // namespace esphome::cmt2300a::testing
#endif  // USE_HOST
