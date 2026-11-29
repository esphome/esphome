#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

#include "esphome/components/mcp2515/mcp2515.h"

namespace esphome::mcp2515::testing {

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

// An MCP2515 behind the real software SPI bus: a register file with the instructions the driver uses (RESET, READ,
// WRITE, BIT MODIFY, READ STATUS), CANSTAT following the mode requested in CANCTRL, and the transmit priority of the
// datasheet (3.2): of the buffers waiting with TXREQ set, the one with the highest TXP is sent first and, with equal
// TXP, the highest-numbered one.
class ChipHardware {
 public:
  ChipHardware() {
    this->cs.level = true;
    this->cs.on_write = [this](bool high) {
      this->selected_ = !high;
      this->pos_ = 0;
      this->bit_ = 0;
      this->byte_ = 0;
    };
    this->miso.on_read = [this]() {
      EXPECT_TRUE(this->selected_);
      if (this->bit_ == 0)
        this->reply_ = this->reply_byte_();
      const bool bit = (this->reply_ >> (7 - this->bit_)) & 1;
      this->byte_ = (this->byte_ << 1) | this->mosi.level;
      if (++this->bit_ == 8) {
        this->byte_done_(this->byte_);
        this->byte_ = 0;
        this->bit_ = 0;
        this->pos_++;
      }
      return bit;
    };
    this->spi.set_clk(&this->clk);
    this->spi.set_mosi(&this->mosi);
    this->spi.set_miso(&this->miso);
    // call() runs setup() and marks the bus set up, so it accepts devices
    this->spi.call();
    this->chip.set_spi_parent(&this->spi);
    this->chip.set_cs_pin(&this->cs);
    this->chip.call();  // setup(): reset, bit rate, filters, normal mode
  }
  ~ChipHardware() { this->chip.spi_teardown(); }

  // The bus is free for the next frame: the chip sends the waiting buffer it picks. Returns false if none waits.
  bool transmit() {
    int pick = -1;
    uint8_t best = 0;
    for (int i = 0; i < N_TXBUFFERS; i++) {
      const uint8_t ctrl = this->regs[MCP2515::TXB[i].CTRL];
      if ((ctrl & TXB_TXREQ) == 0)
        continue;
      const uint8_t priority = ctrl & TXB_TXP;
      if (pick < 0 || priority >= best) {  // equal TXP: the higher buffer number goes first
        pick = i;
        best = priority;
      }
    }
    if (pick < 0)
      return false;
    const uint8_t sidh = this->regs[MCP2515::TXB[pick].SIDH];
    const uint8_t sidl = this->regs[MCP2515::TXB[pick].SIDH + 1];
    this->sent.push_back((sidh << 3) | (sidl >> 5));
    this->regs[MCP2515::TXB[pick].CTRL] &= ~TXB_TXREQ;
    return true;
  }
  int waiting() const {
    int n = 0;
    for (const auto &txb : MCP2515::TXB)
      n += (this->regs[txb.CTRL] & TXB_TXREQ) != 0;
    return n;
  }
  canbus::Error send(uint32_t can_id) {
    const uint8_t data[1] = {static_cast<uint8_t>(can_id)};
    return this->chip.send_data(can_id, false, false, data, sizeof(data));
  }

  MCP2515 chip;
  spi::SPIComponent spi;
  TestPin cs, clk, mosi, miso;
  std::array<uint8_t, 128> regs{};
  std::vector<uint32_t> sent;  // standard ids, in the order they went out on the bus

 protected:
  uint8_t reply_byte_() {
    if (this->instruction_ == INSTRUCTION_READ && this->pos_ >= 2)
      return this->regs[this->addr_++ & 0x7F];  // the address advances with each byte read
    return 0;                                   // READ STATUS: no receive or transmit flags of interest
  }
  void byte_done_(uint8_t value) {
    if (this->pos_ == 0) {
      this->instruction_ = value;
      if (value == INSTRUCTION_RESET)
        this->reset_();
      return;
    }
    switch (this->instruction_) {
      case INSTRUCTION_READ:
        if (this->pos_ == 1)
          this->addr_ = value;
        break;
      case INSTRUCTION_WRITE:
        if (this->pos_ == 1) {
          this->addr_ = value;
        } else {
          this->write_(this->addr_++, value);
        }
        break;
      case INSTRUCTION_BITMOD:
        if (this->pos_ == 1) {
          this->addr_ = value;
        } else if (this->pos_ == 2) {
          this->mask_ = value;
        } else if (this->pos_ == 3) {
          this->write_(this->addr_, (this->regs[this->addr_ & 0x7F] & ~this->mask_) | (value & this->mask_));
        }
        break;
      default:
        break;
    }
  }
  void write_(uint8_t addr, uint8_t value) {
    addr &= 0x7F;
    this->regs[addr] = value;
    if (addr == MCP_CANCTRL)
      this->regs[MCP_CANSTAT] = (this->regs[MCP_CANSTAT] & ~CANSTAT_OPMOD) | (value & CANCTRL_REQOP);
  }
  void reset_() {
    this->regs.fill(0);
    this->regs[MCP_CANCTRL] = 0x87;  // configuration mode
    this->regs[MCP_CANSTAT] = 0x80;
  }

  size_t pos_{0};
  uint8_t instruction_{0};
  uint8_t addr_{0};
  uint8_t mask_{0};
  uint8_t bit_{0};
  uint8_t byte_{0};
  uint8_t reply_{0};
  bool selected_{false};
};

// Frames loaded while others wait (the bus busy) go out in the order they were sent, not highest buffer first.
TEST(MCP2515TxOrder, WaitingFramesLeaveInSendOrder) {
  ChipHardware hw;
  ASSERT_FALSE(hw.chip.is_failed());
  for (uint32_t id : {0x101, 0x102, 0x103})
    ASSERT_EQ(hw.send(id), canbus::ERROR_OK);
  while (hw.transmit()) {
  }
  EXPECT_EQ(hw.sent, (std::vector<uint32_t>{0x101, 0x102, 0x103}));
}

// A frame behind one with the lowest priority is refused, even with a buffer free, until the waiting frames are sent;
// then the order starts again from the highest priority.
TEST(MCP2515TxOrder, FrameBehindTheLowestPriorityWaits) {
  ChipHardware hw;
  ASSERT_FALSE(hw.chip.is_failed());
  for (uint32_t id : {0x101, 0x102, 0x103})
    ASSERT_EQ(hw.send(id), canbus::ERROR_OK);
  ASSERT_TRUE(hw.transmit());                          // 0x101
  ASSERT_EQ(hw.send(0x104), canbus::ERROR_OK);         // behind 0x102 / 0x103, with the lowest priority
  ASSERT_TRUE(hw.transmit());                          // 0x102
  ASSERT_EQ(hw.waiting(), 2);                          // 0x103, 0x104: a buffer is free
  EXPECT_EQ(hw.send(0x105), canbus::ERROR_ALLTXBUSY);  // but 0x105 can't go after 0x104
  EXPECT_EQ(hw.waiting(), 2);
  while (hw.transmit()) {
  }
  ASSERT_EQ(hw.send(0x105), canbus::ERROR_OK);
  while (hw.transmit()) {
  }
  EXPECT_EQ(hw.sent, (std::vector<uint32_t>{0x101, 0x102, 0x103, 0x104, 0x105}));
}

TEST(MCP2515TxOrder, AllBuffersWaiting) {
  ChipHardware hw;
  ASSERT_FALSE(hw.chip.is_failed());
  for (uint32_t id : {0x101, 0x102, 0x103})
    ASSERT_EQ(hw.send(id), canbus::ERROR_OK);
  EXPECT_EQ(hw.send(0x104), canbus::ERROR_ALLTXBUSY);
  EXPECT_EQ(hw.waiting(), 3);
}

// Sends and transmissions interleaved at random: every accepted frame goes out once, in the order it was accepted.
TEST(MCP2515TxOrder, InterleavedSendsKeepTheOrder) {
  ChipHardware hw;
  ASSERT_FALSE(hw.chip.is_failed());
  std::vector<uint32_t> accepted;
  uint32_t next_id = 0x100;  // a new id for every attempt (fewer than 0x700 - 0x100 in all): each frame is unique
  uint32_t lcg = 12345;
  for (int step = 0; step < 2000; step++) {
    lcg = lcg * 1103515245u + 12345u;
    if ((lcg >> 16) % 3 != 0) {  // sends twice as often as the bus frees up, so buffers fill
      ASSERT_LT(next_id, 0x700u);
      if (hw.send(next_id) == canbus::ERROR_OK)
        accepted.push_back(next_id);
      next_id++;
    } else {
      hw.transmit();
    }
  }
  while (hw.transmit()) {
  }
  EXPECT_GT(accepted.size(), 500u);
  EXPECT_EQ(hw.sent, accepted);
}

}  // namespace esphome::mcp2515::testing
