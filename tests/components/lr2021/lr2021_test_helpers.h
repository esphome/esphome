#pragma once
#include <gtest/gtest.h>
#include <deque>
#include <functional>
#include <vector>
#include "esphome/components/lr2021/lr2021.h"
#include "esphome/core/application.h"

namespace esphome::lr2021::testing {

class TestPin : public GPIOPin {
 public:
  void setup() override {}
  void pin_mode(gpio::Flags flags) override {}
  gpio::Flags get_flags() const override { return gpio::FLAG_NONE; }
  size_t dump_summary(char *buffer, size_t len) const override { return snprintf(buffer, len, "test"); }
  bool digital_read() override { return this->on_read ? this->on_read() : this->level; }
  void digital_write(bool level) override {
    this->level = level;
    if (this->on_write) {
      this->on_write(level);
    }
  }
  bool is_internal() override { return false; }

  bool level{false};
  std::function<bool()> on_read;
  std::function<void(bool)> on_write;
};

struct Command {
  uint16_t opcode;
  std::vector<uint8_t> params;
};

static inline uint32_t be32(const std::vector<uint8_t> &p, size_t at) {
  return (uint32_t(p[at]) << 24) | (uint32_t(p[at + 1]) << 16) | (uint32_t(p[at + 2]) << 8) | p[at + 3];
}

// An LR2021 behind the real software SPI adapter. A command is one selection; a read is a command, then a
// selection that clocks out two status bytes and the reply. Any other selection clocks out the status bytes and
// the interrupt flags.
class RadioHardware {
 public:
  RadioHardware() {
    this->cs.level = true;
    this->cs.on_write = [this](bool high) {
      if (!high) {
        this->mosi_bytes_.clear();
        this->bit_ = 0;
        this->byte_ = 0;
        this->responding_ = !this->reply_.empty() || this->reply_pending_;
        this->reply_pending_ = false;
      } else {
        if (this->responding_) {
          this->reply_.clear();
        } else {
          this->end_command_();
        }
      }
    };
    this->miso.on_read = [this]() {
      if (this->bit_ == 0) {
        this->out_ = this->miso_byte_(this->mosi_bytes_.size());
      }
      const bool bit = (this->out_ >> (7 - this->bit_)) & 1;
      this->byte_ = (this->byte_ << 1) | this->mosi.level;
      if (++this->bit_ == 8) {
        this->mosi_bytes_.push_back(this->byte_);
        this->byte_ = 0;
        this->bit_ = 0;
      }
      return bit;
    };
    this->irq_pin.on_read = [this]() { return (this->irq & this->dio_mask) != 0; };
    this->rst.on_write = [this](bool high) {
      if (!high) {
        this->irq = 0;
        this->errors = 0;
        this->rx_fifo.clear();
        this->resets++;
      }
    };
    this->spi.set_clk(&this->clk);
    this->spi.set_mosi(&this->mosi);
    this->spi.set_miso(&this->miso);
    this->spi.call();
    this->radio.set_spi_parent(&this->spi);
    this->radio.set_cs_pin(&this->cs);
    this->radio.set_busy_pin(&this->busy);
    this->radio.set_irq_pin(&this->irq_pin);
    this->radio.set_irq_dio(8);
    this->radio.set_rst_pin(&this->rst);
    this->radio.set_frequency(917000000);
    this->radio.set_tcxo_voltage(TCXO_CTRL_1_6V);
    this->radio.set_crc_enable(true);
    this->radio.set_bandwidth(LR2021_BW_250000);
    this->radio.set_spreading_factor(7);
    this->radio.set_preamble_size(8);
  }
  ~RadioHardware() {
    App.scheduler.cancel_interval(&this->radio, uint32_t{0});
    this->radio.spi_teardown();
  }

  void configure(bool lora = true, bool rx = true) {
    this->radio.set_modulation(lora ? PACKET_TYPE_LORA : PACKET_TYPE_GFSK);
    if (!lora) {
      this->radio.set_bandwidth(LR2021_BW_238100);
      this->radio.set_bitrate(100000);
      this->radio.set_deviation(50000);
      this->radio.set_sync_value({0x2D, 0xD4});
    }
    this->radio.set_rx_start(rx);
    this->radio.call();
  }

  // A packet sent to the chip, which keeps it only while in RX; single RX then stops
  void receive(const std::vector<uint8_t> &packet) {
    if (!this->receiving) {
      return;
    }
    this->rx_fifo.insert(this->rx_fifo.end(), packet.begin(), packet.end());
    this->rx_length = packet.size();
    this->irq |= IRQ_RX_DONE;
    this->receiving = !this->rx_single;
  }

  void clear_trace() { this->commands.clear(); }

  std::vector<uint16_t> opcodes() const {
    std::vector<uint16_t> result;
    for (const auto &command : this->commands)
      result.push_back(command.opcode);
    return result;
  }

  bool sent(uint16_t opcode) const {
    for (const auto &command : this->commands)
      if (command.opcode == opcode)
        return true;
    return false;
  }

  const Command *last(uint16_t opcode) const {
    for (auto it = this->commands.rbegin(); it != this->commands.rend(); ++it)
      if (it->opcode == opcode)
        return &*it;
    return nullptr;
  }

  LR2021 radio;
  spi::SPIComponent spi;
  TestPin cs, busy, irq_pin, rst, clk, mosi, miso;
  std::vector<Command> commands;
  std::deque<uint8_t> rx_fifo;
  std::vector<uint8_t> tx_fifo;
  std::vector<uint32_t> calibrations;
  size_t rx_length{0};
  uint32_t irq{0};
  uint32_t dio_mask{0};
  uint32_t frequency{0};
  uint16_t errors{0};
  // Errors that each front end calibration raises
  uint16_t calibration_errors{0};
  // Errors that the startup calibration raises
  uint16_t startup_errors{0};
  unsigned resets{0};
  unsigned sends{0};
  bool receiving{false};
  bool rx_single{false};
  bool present{true};
  bool auto_complete{true};
  // Called as each command ends, with its opcode
  std::function<void(uint16_t)> on_command;

 protected:
  static constexpr uint8_t STAT1 = 0x04;

  uint8_t miso_byte_(size_t pos) {
    if (!this->present) {
      return 0;
    }
    if (this->responding_) {
      if (pos < 2) {
        return pos == 0 ? STAT1 : 0;
      }
      return pos - 2 < this->reply_.size() ? this->reply_[pos - 2] : 0;
    }
    // The receive FIFO is read in the command's own selection
    if (pos >= 2 && this->mosi_bytes_.size() >= 2 && this->mosi_bytes_[0] == (CMD_READ_RX_FIFO >> 8) &&
        this->mosi_bytes_[1] == (CMD_READ_RX_FIFO & 0xFF)) {
      if (this->rx_fifo.empty()) {
        return 0;
      }
      const uint8_t byte = this->rx_fifo.front();
      this->rx_fifo.pop_front();
      return byte;
    }
    switch (pos) {
      case 0:
        return STAT1;
      case 1:
        return 0;
      case 2:
        return this->irq >> 24;
      case 3:
        return this->irq >> 16;
      case 4:
        return this->irq >> 8;
      case 5:
        return this->irq;
      default:
        return 0;
    }
  }

  void respond_(std::vector<uint8_t> reply) {
    this->reply_ = std::move(reply);
    this->reply_pending_ = true;
  }

  void end_command_() {
    if (this->mosi_bytes_.size() < 2) {
      return;
    }
    const uint16_t opcode = (this->mosi_bytes_[0] << 8) | this->mosi_bytes_[1];
    if (opcode == CMD_NOP) {
      return;
    }
    const std::vector<uint8_t> p(this->mosi_bytes_.begin() + 2, this->mosi_bytes_.end());
    this->commands.push_back({opcode, p});
    switch (opcode) {
      case CMD_GET_VERSION:
        this->respond_({0x01, 0x18});
        break;
      case CMD_GET_ERRORS:
        this->respond_({uint8_t(this->errors >> 8), uint8_t(this->errors)});
        break;
      case CMD_CLEAR_ERRORS:
        this->errors = 0;
        break;
      case CMD_GET_RX_FIFO_LEVEL:
        this->respond_({uint8_t(this->rx_fifo.size() >> 8), uint8_t(this->rx_fifo.size())});
        break;
      case CMD_GET_RX_PKT_LENGTH:
        this->respond_({uint8_t(this->rx_length >> 8), uint8_t(this->rx_length)});
        break;
      case CMD_GET_LORA_PACKET_STATUS:
        // SNR 10 dB, RSSI -80 dBm
        this->respond_({0, 0, 40, 80, 0, 0, 0, 0, 0});
        break;
      case CMD_GET_GFSK_PACKET_STATUS:
        // RSSI -96 dBm
        this->respond_({0, 0, 96, 0, 0, 0});
        break;
      case CMD_GET_RSSI_INST:
        // -100 dBm
        this->respond_({100, 0});
        break;
      case CMD_READ_REG_MEM_32:
        this->respond_({0, 0, 0, 0});
        break;
      case CMD_CLEAR_IRQ:
        this->irq &= ~be32(p, 0);
        break;
      case CMD_SET_DIO_IRQ_CONFIG:
        if (p[0] == 8) {
          this->dio_mask = be32(p, 1);
        }
        break;
      case CMD_CLEAR_RX_FIFO:
        this->rx_fifo.clear();
        break;
      case CMD_CLEAR_TX_FIFO:
        this->tx_fifo.clear();
        break;
      case CMD_WRITE_TX_FIFO:
        this->tx_fifo.insert(this->tx_fifo.end(), p.begin(), p.end());
        break;
      case CMD_CALIBRATE:
        this->errors |= this->startup_errors;
        break;
      case CMD_CALIB_FRONT_END:
        this->calibrations.push_back(((p[0] << 8) | p[1]) * 4000000u);
        this->errors |= this->calibration_errors;
        break;
      case CMD_SET_RF_FREQUENCY:
        this->frequency = be32(p, 0);
        break;
      case CMD_SET_RX:
        this->receiving = true;
        this->rx_single = (p[0] | p[1] | p[2]) == 0;
        break;
      case CMD_SET_TX:
        this->receiving = false;
        this->sends++;
        if (this->auto_complete) {
          this->irq |= IRQ_TX_DONE;
        }
        break;
      case CMD_SET_STANDBY:
      case CMD_SET_SLEEP:
        this->receiving = false;
        break;
      default:
        break;
    }
    if (this->on_command) {
      this->on_command(opcode);
    }
  }

  std::vector<uint8_t> mosi_bytes_;
  std::vector<uint8_t> reply_;
  bool reply_pending_{false};
  bool responding_{false};
  uint8_t bit_{0};
  uint8_t byte_{0};
  uint8_t out_{0};
};

class PacketListener : public LR2021Listener {
 public:
  void on_packet(std::span<const uint8_t> packet, float rssi, float snr) override {
    this->packets.emplace_back(packet.begin(), packet.end());
    this->rssi = rssi;
    this->snr = snr;
  }
  std::vector<std::vector<uint8_t>> packets;
  float rssi{};
  float snr{};
};

}  // namespace esphome::lr2021::testing
