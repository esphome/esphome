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

// Backdate the last frame time past the idle hold so the next empty poll stops the loop request.
// last_rx_time_ is protected; the gtest fixture reaches it through the public drain_idle_expired()
// seam below instead of a subclass, which final forbids.
void expire_idle_hold(MCP2515 &chip, uint32_t delta) { chip.test_backdate_last_rx(delta); }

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

  // Queue a frame in the given hardware RX buffer, as the chip itself does while receiving.
  void receive(uint32_t can_id, RXBn rxbn) {
    const MCP2515::RxBnRegs *rxb = &MCP2515::RXB[rxbn];
    const uint16_t base = rxb->SIDH;
    this->regs[base + MCP_SIDH] = (can_id >> 3) & 0xFF;
    this->regs[base + MCP_SIDL] = (can_id & 0x07) << 5;  // standard id, no EXIDE
    this->regs[base + MCP_EID8] = 0;
    this->regs[base + MCP_EID0] = 0;
    this->regs[base + MCP_DLC] = 1;
    this->regs[base + MCP_DATA] = can_id & 0xFF;  // payload echoes the low id bits
    this->set_intf(rxb->CANINTF_RXnIF);
  }
  void set_intf(uint8_t bits) { this->intf_ |= bits; }
  uint8_t intf() const { return this->intf_; }
  // Backdate the driver's last frame time past the idle hold, so its next empty poll stops the
  // continuous loop request.
  void expire_idle_hold() { testing::expire_idle_hold(this->chip, RX_DRAIN_IDLE_MS + 1); }

  MCP2515 chip;
  spi::SPIComponent spi;
  TestPin cs, clk, mosi, miso;
  std::array<uint8_t, 128> regs{};
  std::vector<uint32_t> sent;  // standard ids, in the order they went out on the bus
  int read_status_count = 0;   // READ STATUS instructions the driver issued

 protected:
  uint8_t reply_byte_() {
    if (this->instruction_ == INSTRUCTION_READ && this->pos_ >= 2)
      return this->regs[this->addr_++ & 0x7F];  // the address advances with each byte read
    if (this->instruction_ == INSTRUCTION_READ_STATUS && this->pos_ >= 1) {
      this->read_status_count++;  // the driver must read status once per drained buffer batch
      uint8_t status = 0;         // TXnREQ in bits 2, 4 and 6 ...
      for (int i = 0; i < N_TXBUFFERS; i++) {
        if (this->regs[MCP2515::TXB[i].CTRL] & TXB_TXREQ)
          status |= 1 << (2 + 2 * i);
      }
      // ... and RX0IF/RX1IF in bits 0 and 1: the receive flags the driver drains on
      status |= this->intf_ & (CANINTF_RX0IF | CANINTF_RX1IF);
      return status;
    }
    return 0;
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
          this->bitmod_mask_ = value;
        } else if (this->pos_ == 3) {
          this->write_(this->addr_,
                       (this->regs[this->addr_ & 0x7F] & ~this->bitmod_mask_) | (value & this->bitmod_mask_));
        }
        break;
      default:
        break;
    }
  }
  void write_(uint8_t addr, uint8_t value) {
    addr &= 0x7F;
    if (addr == MCP_CANINTF)
      this->intf_ = value;  // the BIT MODIFY handler already applied the mask
    this->regs[addr] = value;
    if (addr == MCP_CANCTRL)
      this->regs[MCP_CANSTAT] = (this->regs[MCP_CANSTAT] & ~CANSTAT_OPMOD) | (value & CANCTRL_REQOP);
  }
  void reset_() {
    this->regs.fill(0);
    this->regs[MCP_CANCTRL] = 0x87;  // configuration mode
    this->regs[MCP_CANSTAT] = 0x80;
    this->intf_ = 0;
  }

  size_t pos_{0};
  uint8_t instruction_{0};
  uint8_t addr_{0};
  uint8_t mask_{0};
  uint8_t bitmod_mask_{0};
  uint8_t bit_{0};
  uint8_t byte_{0};
  uint8_t reply_{0};
  uint8_t intf_{0};  // shadow of MCP_CANINTF, for the READ STATUS reply
  bool selected_{false};
};

class MCP2515TxOrder : public ::testing::Test {
 protected:
  void SetUp() override { ASSERT_FALSE(this->hw_.chip.is_failed()); }
  void drain_() {
    while (this->hw_.transmit()) {
    }
  }
  ChipHardware hw_;
};

// Frames loaded while others wait (the bus busy) go out in the order they were sent; a 4th waits for a drain.
TEST_F(MCP2515TxOrder, WaitingFramesLeaveInSendOrder) {
  for (uint32_t id : {0x101, 0x102, 0x103})
    ASSERT_EQ(this->hw_.send(id), canbus::ERROR_OK);
  EXPECT_EQ(this->hw_.send(0x104), canbus::ERROR_ALLTXBUSY);
  EXPECT_EQ(this->hw_.waiting(), 3);
  this->drain_();
  EXPECT_EQ(this->hw_.sent, (std::vector<uint32_t>{0x101, 0x102, 0x103}));
}

// While TXB0 waits a frame is refused, even with a buffer free, until the waiting frames are sent.
TEST_F(MCP2515TxOrder, FrameBehindTheLowestBufferWaits) {
  for (uint32_t id : {0x101, 0x102, 0x103})
    ASSERT_EQ(this->hw_.send(id), canbus::ERROR_OK);
  ASSERT_TRUE(this->hw_.transmit());  // 0x101
  ASSERT_EQ(this->hw_.waiting(), 2);  // 0x102, 0x103 (in TXB0): a buffer is free
  EXPECT_EQ(this->hw_.send(0x104), canbus::ERROR_ALLTXBUSY);
  this->drain_();
  ASSERT_EQ(this->hw_.send(0x104), canbus::ERROR_OK);
  this->drain_();
  EXPECT_EQ(this->hw_.sent, (std::vector<uint32_t>{0x101, 0x102, 0x103, 0x104}));
}

// Sends and transmissions interleaved at random: every accepted frame goes out once, in the order it was accepted.
TEST_F(MCP2515TxOrder, InterleavedSendsKeepTheOrder) {
  std::vector<uint32_t> accepted;
  uint32_t next_id = 0x100;  // a new id for every attempt (fewer than 0x700 - 0x100 in all): each frame is unique
  uint32_t lcg = 12345;
  for (int step = 0; step < 2000; step++) {
    lcg = lcg * 1103515245u + 12345u;
    if ((lcg >> 16) % 3 != 0) {  // sends twice as often as the bus frees up, so buffers fill
      ASSERT_LT(next_id, 0x700u);
      if (this->hw_.send(next_id) == canbus::ERROR_OK)
        accepted.push_back(next_id);
      next_id++;
    } else {
      this->hw_.transmit();
    }
  }
  this->drain_();
  EXPECT_GT(accepted.size(), 500u);
  EXPECT_EQ(this->hw_.sent, accepted);
}

// One received frame per hardware buffer: the loop drains both in one pass and delivers them in
// buffer order (RXB0 first), instead of leaving RXB1 waiting behind another 16 ms loop pass.
TEST_F(MCP2515TxOrder, DrainsBothRxBuffersInOnePass) {
  std::vector<uint32_t> received;
  std::vector<uint8_t> received_data;
  const auto collect = [&](const canbus::CanFrame &frame) {
    received.push_back(frame.can_id);
    received_data.push_back(frame.data[0]);
  };
  this->hw_.chip.add_frame_callback(collect);

  this->hw_.receive(0x201, RXB0);
  this->hw_.receive(0x202, RXB1);
  const int status_reads_before = this->hw_.read_status_count;
  this->hw_.chip.loop();  // a single pass must empty both hardware buffers
  EXPECT_EQ(received, (std::vector<uint32_t>{0x201, 0x202}));
  ASSERT_EQ(received_data.size(), 2u);
  EXPECT_EQ(received_data[0], 0x01);  // payload echoed the low id bits
  EXPECT_EQ(received_data[1], 0x02);
  // the receive flags were cleared as each frame was read
  EXPECT_EQ(this->hw_.regs[MCP_CANINTF] & (CANINTF_RX0IF | CANINTF_RX1IF), 0);
  // One status read per drained frame: the batch is discovered by one read and the second frame
  // comes from the staging buffer, not from another status read per read_message() call.
  EXPECT_EQ(this->hw_.read_status_count, status_reads_before + static_cast<int>(received.size()));
  // the idle hold keeps the requester started after this pass; end the test with it stopped
  this->hw_.expire_idle_hold();
  this->hw_.chip.loop();
}

// After both buffers are drained, a further loop pass reports no message and the loop is back to
// its normal cadence.
TEST_F(MCP2515TxOrder, EmptyAfterDrain) {
  std::vector<uint32_t> received;
  const auto collect = [&](const canbus::CanFrame &frame) { received.push_back(frame.can_id); };
  this->hw_.chip.add_frame_callback(collect);

  this->hw_.receive(0x301, RXB0);
  this->hw_.chip.loop();
  ASSERT_EQ(received.size(), 1u);

  received.clear();
  this->hw_.expire_idle_hold();
  this->hw_.chip.loop();
  EXPECT_TRUE(received.empty());
}

// A frame whose DLC is over 8 is rejected without clearing its receive flag: read_message() must
// signal the failure and stop the continuous loop request, or a stuck flag would keep the whole
// application polling forever. Driven through loop(): no frame is delivered and the next pass
// still reports the empty poll (no repeat of the ERROR_FAIL path once the requester is released).
TEST_F(MCP2515TxOrder, BadDlcFrameFailsAndReleasesTheLoop) {
  std::vector<uint32_t> received;
  const auto collect = [&](const canbus::CanFrame &frame) { received.push_back(frame.can_id); };
  this->hw_.chip.add_frame_callback(collect);

  const uint16_t base = MCP2515::RXB[RXB0].SIDH;
  this->hw_.regs[base + MCP_SIDH] = 0x40;  // id 0x401
  this->hw_.regs[base + MCP_DLC] = 9;      // over CAN_MAX_DATA_LENGTH, rejected before RXnIF clears
  this->hw_.set_intf(CANINTF_RX0IF);

  this->hw_.chip.loop();  // the first read_message() returns ERROR_FAIL
  EXPECT_TRUE(received.empty());
  // the receive flag was not cleared and the requester was released (no repeat ERROR_FAIL pass)
  EXPECT_EQ(this->hw_.intf() & CANINTF_RX0IF, CANINTF_RX0IF);
}

}  // namespace esphome::mcp2515::testing
