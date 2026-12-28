#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

#include "esphome/components/mcp2515/mcp2515.h"
#include "esphome/core/application.h"
#include "esphome/core/gpio.h"
#include "esphome/core/helpers.h"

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
  explicit ChipHardware(InternalGPIOPin *interrupt_pin = nullptr) {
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
    this->chip.set_interrupt_pin(interrupt_pin);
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
    this->regs[MCP_CANINTF] |= rxb->CANINTF_RXnIF;
  }
  // One main loop pass at the loop time in now
  void loop() {
    LoopBlockingGuard{nullptr, nullptr, this->now};  // sets the loop's cached time
    this->chip.loop();
  }

  uint32_t now{1000};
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
      this->read_status_count++;
      uint8_t status = this->regs[MCP_CANINTF] & (CANINTF_RX0IF | CANINTF_RX1IF);  // RXnIF in bits 0 and 1
      for (int i = 0; i < N_TXBUFFERS; i++) {
        if (this->regs[MCP2515::TXB[i].CTRL] & TXB_TXREQ)
          status |= 1 << (2 + 2 * i);
      }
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

// Lets the fast loop lapse after a test, so the next one starts with the loop at its normal cadence.
static void expect_fast_loop_released(ChipHardware &hw) {
  hw.now += 1000;
  hw.loop();
  EXPECT_FALSE(HighFrequencyLoopRequester::is_high_frequency());
}

class MCP2515TxOrder : public ::testing::Test {
 protected:
  void SetUp() override { ASSERT_FALSE(this->hw_.chip.is_failed()); }
  void TearDown() override { expect_fast_loop_released(this->hw_); }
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

// Delivers every queued frame through the canbus loop, RXB0 before RXB1, and clears both receive flags.
static void expect_both_buffers_delivered(ChipHardware &hw) {
  std::vector<uint32_t> received;
  hw.chip.add_frame_callback([&](const canbus::CanFrame &frame) { received.push_back(frame.can_id); });
  hw.receive(0x201, RXB0);
  hw.receive(0x202, RXB1);
  hw.loop();
  EXPECT_EQ(received, (std::vector<uint32_t>{0x201, 0x202}));
  EXPECT_EQ(hw.regs[MCP_CANINTF] & (CANINTF_RX0IF | CANINTF_RX1IF), 0);
}

// Without an interrupt pin the error interrupts stay enabled and READ STATUS is polled, as before.
TEST_F(MCP2515TxOrder, PollingReceivesFrames) {
  EXPECT_EQ(this->hw_.regs[MCP_CANINTE], CANINTF_RX0IF | CANINTF_RX1IF | CANINTF_ERRIF | CANINTF_MERRF);
  expect_both_buffers_delivered(this->hw_);
}

// Classic CAN treats a DLC of 9 to 15 as 8 bytes. The frame is read and its receive flag cleared, so it does not
// block every frame after it.
TEST_F(MCP2515TxOrder, LongDlcFrameDoesNotStallReception) {
  std::vector<canbus::CanFrame> received;
  this->hw_.chip.add_frame_callback([&](const canbus::CanFrame &frame) { received.push_back(frame); });

  this->hw_.receive(0x100, RXB0);
  this->hw_.regs[MCP2515::RXB[RXB0].SIDH + MCP_DLC] = 9;
  this->hw_.loop();
  ASSERT_EQ(received.size(), 1u);
  EXPECT_EQ(received[0].can_data_length_code, 9);
  EXPECT_EQ(received[0].payload_length(), 8);

  for (uint32_t id = 0x101; id < 0x101 + 99; id++) {
    this->hw_.receive(id, RXB0);
    this->hw_.loop();
  }
  ASSERT_EQ(received.size(), 100u);
  for (uint32_t i = 1; i < received.size(); i++)
    EXPECT_EQ(received[i].can_id, 0x100 + i);
}

// Without the INT pin the loop runs continuously from the first frame until RX_DRAIN_IDLE_MS after the last one, so
// the two hardware buffers are read faster than the default 16 ms loop interval.
TEST_F(MCP2515TxOrder, FastLoopHeldAfterTheLastFrame) {
  EXPECT_FALSE(HighFrequencyLoopRequester::is_high_frequency());
  this->hw_.receive(0x301, RXB0);
  this->hw_.loop();
  EXPECT_TRUE(HighFrequencyLoopRequester::is_high_frequency());
  this->hw_.now += RX_DRAIN_IDLE_MS - 1;
  this->hw_.loop();
  EXPECT_TRUE(HighFrequencyLoopRequester::is_high_frequency());
  this->hw_.now += 1;
  this->hw_.loop();
  EXPECT_FALSE(HighFrequencyLoopRequester::is_high_frequency());
}

class MCP2515Interrupt : public ::testing::Test {
 protected:
  void SetUp() override { ASSERT_FALSE(this->hw_.chip.is_failed()); }
  void TearDown() override { expect_fast_loop_released(this->hw_); }
  InternalGPIOPin pin_{};
  ChipHardware hw_{&this->pin_};
};

// INT wakes the loop on a falling edge and only the receive interrupts drive it: the error flags are never cleared,
// so they would hold INT low after the first bus error.
TEST_F(MCP2515Interrupt, EnablesOnlyReceiveInterrupts) {
  EXPECT_EQ(this->hw_.regs[MCP_CANINTE], CANINTF_RX0IF | CANINTF_RX1IF);
#ifdef USE_HOST  // clang-tidy also compiles this file for ESP32, whose pin does not record the type
  EXPECT_EQ(this->pin_.get_interrupt_type(), gpio::INTERRUPT_FALLING_EDGE);
#endif
}

// INT is active low; the host pin reads as its inverted flag. A high pin means nothing to read: no READ STATUS.
TEST_F(MCP2515Interrupt, HighPinSkipsReadStatus) {
  this->pin_.set_inverted(true);
  std::vector<uint32_t> received;
  this->hw_.chip.add_frame_callback([&](const canbus::CanFrame &frame) { received.push_back(frame.can_id); });
  this->hw_.receive(0x201, RXB0);
  const int status_reads_before = this->hw_.read_status_count;
  this->hw_.loop();
  EXPECT_TRUE(received.empty());
  EXPECT_EQ(this->hw_.read_status_count, status_reads_before);
}

TEST_F(MCP2515Interrupt, LowPinReceivesFrames) {
  this->pin_.set_inverted(false);
  expect_both_buffers_delivered(this->hw_);
}

// With the INT pin the loop sleeps between frames: the pin wakes it, so the fast loop never starts.
TEST_F(MCP2515Interrupt, NeverRunsTheFastLoop) {
  this->pin_.set_inverted(false);
  this->hw_.receive(0x201, RXB0);
  this->hw_.loop();
  EXPECT_FALSE(HighFrequencyLoopRequester::is_high_frequency());
}

// INT stays low while any receive flag is set, so a frame arriving before the last flag is cleared brings no new
// falling edge. Each pass reads while the pin is low, without waiting for an edge.
TEST_F(MCP2515Interrupt, LowPinIsReadWithoutANewEdge) {
  this->pin_.set_inverted(false);
  std::vector<uint32_t> received;
  this->hw_.chip.add_frame_callback([&](const canbus::CanFrame &frame) {
    received.push_back(frame.can_id);
    if (frame.can_id == 0x201)
      this->hw_.receive(0x202, RXB1);  // arrives while RXB0 is still being handled
  });
  this->hw_.receive(0x201, RXB0);
  this->hw_.loop();
  this->hw_.receive(0x203, RXB0);  // a flag left set between passes
  this->hw_.loop();
  EXPECT_EQ(received, (std::vector<uint32_t>{0x201, 0x202, 0x203}));
  EXPECT_EQ(this->hw_.regs[MCP_CANINTF] & (CANINTF_RX0IF | CANINTF_RX1IF), 0);
}

// A pass that stops at max_frames_per_loop leaves INT low, which brings no new falling edge: the pass wakes the loop
// again itself until the pin goes high.
TEST_F(MCP2515Interrupt, PinStillLowAfterAPassWakesTheLoop) {
  this->pin_.set_inverted(false);
  this->hw_.chip.set_max_frames_per_loop(1);
  std::vector<uint32_t> received;
  this->hw_.chip.add_frame_callback([&](const canbus::CanFrame &frame) { received.push_back(frame.can_id); });
  this->hw_.receive(0x201, RXB0);
  this->hw_.receive(0x202, RXB1);
  wake_request_take();

  this->hw_.loop();
  EXPECT_EQ(received, (std::vector<uint32_t>{0x201}));
  EXPECT_TRUE(wake_request_take());

  this->hw_.loop();
  EXPECT_EQ(received, (std::vector<uint32_t>{0x201, 0x202}));
  EXPECT_TRUE(wake_request_take());

  this->pin_.set_inverted(true);  // both flags cleared: INT goes high
  this->hw_.loop();
  EXPECT_FALSE(wake_request_take());
}

}  // namespace esphome::mcp2515::testing
