#include <gtest/gtest.h>
#include <functional>
#include <vector>
#include "esphome/components/lr1110/lr1110.h"
#include "esphome/core/application.h"

namespace esphome::lr1110::testing {

static constexpr uint16_t GET_VERSION = 0x0101;
static constexpr uint16_t READ_BUFFER = 0x010A;
static constexpr uint16_t GET_ERRORS = 0x010D;
static constexpr uint16_t SET_DIO_IRQ_PARAMS = 0x0113;
static constexpr uint16_t CLEAR_IRQ = 0x0114;
static constexpr uint16_t GET_RX_BUFFER_STATUS = 0x0203;
static constexpr uint16_t GET_PACKET_STATUS = 0x0204;
static constexpr uint16_t SET_SLEEP = 0x011B;
static constexpr uint16_t SET_STANDBY = 0x011C;
static constexpr uint16_t SET_RX = 0x0209;
static constexpr uint16_t SET_TX = 0x020A;
static constexpr uint32_t RECONFIGURE_INTERVAL_MS = 5000;
static constexpr uint32_t IRQ_TX_DONE = 1UL << 2;
static constexpr uint32_t IRQ_RX_DONE = 1UL << 3;
static constexpr uint32_t IRQ_COMMAND_ERROR = 1UL << 22;
static constexpr uint8_t RX_BUFFER_START = 7;
// Command status in bits 3:1 of Stat1
static constexpr uint8_t STAT1_CMD_FAIL = 0 << 1;
static constexpr uint8_t STAT1_CMD_DAT = 3 << 1;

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
  bool is_internal() override { return false; }

  bool level{false};
  std::function<bool()> on_read;
  std::function<void(bool)> on_write;
};

static uint32_t be32(const std::vector<uint8_t> &bytes, size_t pos) {
  return encode_uint32(bytes[pos], bytes[pos + 1], bytes[pos + 2], bytes[pos + 3]);
}

// A radio behind the real software SPI adapter. Each chip-select window is one transaction;
// the window after a query carries its answer behind one status byte, any other window
// answers with two status bytes and the interrupt flags.
class RadioHardware {
 public:
  RadioHardware() {
    this->cs.level = true;
    this->cs.on_write = [this](bool high) {
      if (!high) {
        this->selected_ = true;
        this->window_.clear();
        this->answering_ = this->pending_query_;
        this->pending_query_ = 0;
        this->bit_ = 0;
        this->byte_ = 0;
      } else if (this->selected_) {
        this->selected_ = false;
        this->end_window_();
      }
    };
    this->miso.on_read = [this]() {
      EXPECT_TRUE(this->selected_);
      const bool bit = (this->reply_byte_() >> (7 - this->bit_)) & 1;
      this->byte_ = (this->byte_ << 1) | this->mosi.level;
      if (++this->bit_ == 8) {
        this->window_.push_back(this->byte_);
        this->byte_ = 0;
        this->bit_ = 0;
      }
      return bit;
    };
    this->irq_pin.on_read = [this]() { return (this->irq & this->irq_mask) != 0; };
    // A reset clears the interrupt flags, and setup() then restores the configuration
    this->rst.on_write = [this](bool high) {
      if (!high) {
        this->configuration_lost = false;
        this->irq = 0;
      }
    };
    this->spi.set_clk(&this->clk);
    this->spi.set_mosi(&this->mosi);
    this->spi.set_miso(&this->miso);
    // call() runs setup() and marks the bus set up, so it accepts devices
    this->spi.call();
    this->radio.set_spi_parent(&this->spi);
    this->radio.set_cs_pin(&this->cs);
    this->radio.set_busy_pin(&this->busy);
    this->radio.set_irq_pin(&this->irq_pin);
    this->radio.set_rst_pin(&this->rst);
    this->radio.set_frequency(868300000);
    this->radio.set_modulation(7, 4, 1, false);
    this->radio.set_crc_enable(true);
    this->radio.set_rx_start(true);
  }
  ~RadioHardware() {
    // The reconfigure interval (id 0) must not outlive the radio
    App.scheduler.cancel_interval(&this->radio, uint32_t{0});
    this->radio.spi_teardown();
  }

  LR1110 radio;
  spi::SPIComponent spi;
  TestPin cs, busy, irq_pin, rst, clk, mosi, miso;
  std::vector<uint8_t> packet{0x11, 0x22, 0x33};
  uint32_t irq{0};
  uint32_t irq_mask{0};
  // The last command that set the radio's mode
  uint16_t last_mode{0};
  // A query the radio answers with CMD_FAIL
  uint16_t rejected_query{0};
  // The radio reset by itself and refuses SET_RX until it is configured again
  bool configuration_lost{false};

 protected:
  void end_window_() {
    if (this->answering_ != 0 || this->window_.size() < 2)
      return;
    const uint16_t opcode = encode_uint16(this->window_[0], this->window_[1]);
    switch (opcode) {
      case GET_VERSION:
      case GET_ERRORS:
      case GET_RX_BUFFER_STATUS:
      case GET_PACKET_STATUS:
        this->pending_query_ = opcode;
        break;
      case READ_BUFFER:
        EXPECT_EQ(this->window_[2], RX_BUFFER_START);
        this->pending_query_ = opcode;
        break;
      case SET_DIO_IRQ_PARAMS:
        this->irq_mask = be32(this->window_, 2);
        break;
      case CLEAR_IRQ:
        this->irq &= ~be32(this->window_, 2);
        break;
      case SET_RX:
        if (this->configuration_lost) {
          this->irq |= IRQ_COMMAND_ERROR;
          break;
        }
        this->last_mode = opcode;
        break;
      case SET_SLEEP:
      case SET_STANDBY:
        this->last_mode = opcode;
        break;
      case SET_TX:
        this->irq |= IRQ_TX_DONE;
        break;
      default:
        break;
    }
  }

  uint8_t reply_byte_() const {
    const size_t pos = this->window_.size();
    if (this->answering_ == 0)
      return pos >= 2 && pos < 6 ? static_cast<uint8_t>(this->irq >> (8 * (5 - pos))) : 0;
    if (pos == 0)
      return this->answering_ == this->rejected_query ? STAT1_CMD_FAIL : STAT1_CMD_DAT;
    const size_t index = pos - 1;
    switch (this->answering_) {
      case GET_VERSION: {
        // Hardware version, LR1110, firmware 4.1
        static constexpr uint8_t VERSION[4] = {0x22, 0x01, 0x04, 0x01};
        return index < 4 ? VERSION[index] : 0;
      }
      case GET_RX_BUFFER_STATUS:
        return index == 0 ? this->packet.size() : RX_BUFFER_START;
      case GET_PACKET_STATUS: {
        static constexpr uint8_t STATUS[3] = {80, 40, 84};
        return index < 3 ? STATUS[index] : 0;
      }
      case READ_BUFFER:
        return index < this->packet.size() ? this->packet[index] : 0;
      default:
        return 0;
    }
  }

  std::vector<uint8_t> window_;
  uint16_t pending_query_{0};
  uint16_t answering_{0};
  bool selected_{false};
  uint8_t bit_{0};
  uint8_t byte_{0};
};

static std::vector<std::vector<uint8_t>> received;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static void on_packet(const ByteView &packet, const float & /*rssi*/, const float & /*snr*/) {
  received.emplace_back(packet.begin(), packet.end());
}

using ModeChange = void (LR1110::*)();

class LR1110ModeChange : public ::testing::TestWithParam<ModeChange> {};

// A packet that waits for loop() when the mode changes is delivered, once, not dropped
TEST_P(LR1110ModeChange, DeliversWaitingPacket) {
  received.clear();
  RadioHardware hw;
  hw.radio.set_on_packet(on_packet);
  hw.radio.call();
  ASSERT_FALSE(hw.radio.is_failed());
  hw.irq = IRQ_RX_DONE;
  (hw.radio.*GetParam())();
  hw.radio.loop();
  EXPECT_EQ(received, (std::vector<std::vector<uint8_t>>{hw.packet}));
  EXPECT_EQ(hw.irq, 0u);
}

INSTANTIATE_TEST_SUITE_P(RxStandbySleep, LR1110ModeChange,
                         ::testing::Values(&LR1110::set_mode_rx, &LR1110::set_mode_standby, &LR1110::set_mode_sleep));

// An error that comes with a packet is not hidden by delivering the packet: the recovery starts
TEST(LR1110Errors, ErrorWithAPacketStartsTheRecovery) {
  received.clear();
  RadioHardware hw;
  hw.radio.set_on_packet(on_packet);
  hw.radio.call();
  ASSERT_FALSE(hw.radio.is_failed());
  hw.irq = IRQ_RX_DONE | IRQ_COMMAND_ERROR;
  hw.radio.loop();
  EXPECT_TRUE(received.empty());
  EXPECT_TRUE(hw.radio.status_has_warning());
}

// A query the radio rejects is not read as data: the packet is dropped and the recovery starts
TEST(LR1110Errors, RejectedQueryStartsTheRecovery) {
  received.clear();
  RadioHardware hw;
  hw.radio.set_on_packet(on_packet);
  hw.radio.call();
  ASSERT_FALSE(hw.radio.is_failed());
  hw.rejected_query = GET_RX_BUFFER_STATUS;
  hw.irq = IRQ_RX_DONE;
  hw.radio.loop();
  EXPECT_TRUE(received.empty());
  EXPECT_TRUE(hw.radio.status_has_warning());
}

// A radio that reset by itself refuses SET_RX: the recovery starts and configures it again
TEST(LR1110Errors, RefusedReceiveStartsTheRecovery) {
  RadioHardware hw;
  hw.radio.call();
  ASSERT_FALSE(hw.radio.is_failed());
  hw.configuration_lost = true;
  hw.last_mode = 0;
  hw.radio.set_mode_rx();
  EXPECT_TRUE(hw.radio.status_has_warning());
  delay(RECONFIGURE_INTERVAL_MS);
  App.scheduler.call(millis());
  EXPECT_EQ(hw.last_mode, SET_RX);
  EXPECT_FALSE(hw.radio.status_has_warning());
}

struct ModeCase {
  ModeChange change;
  uint16_t mode_command;
};

class LR1110ModeAfterRecovery : public ::testing::TestWithParam<ModeCase> {};

// A mode change that finds BUSY stuck is not lost: the recovery sets the mode asked for
TEST_P(LR1110ModeAfterRecovery, SetsTheRequestedMode) {
  RadioHardware hw;
  hw.radio.call();
  ASSERT_FALSE(hw.radio.is_failed());
  hw.irq = IRQ_RX_DONE;
  hw.busy.level = true;
  (hw.radio.*GetParam().change)();
  hw.busy.level = false;
  hw.last_mode = 0;
  delay(RECONFIGURE_INTERVAL_MS);
  App.scheduler.call(millis());
  EXPECT_EQ(hw.last_mode, GetParam().mode_command);
}

INSTANTIATE_TEST_SUITE_P(RxStandbySleep, LR1110ModeAfterRecovery,
                         ::testing::Values(ModeCase{&LR1110::set_mode_rx, SET_RX},
                                           ModeCase{&LR1110::set_mode_standby, SET_STANDBY},
                                           ModeCase{&LR1110::set_mode_sleep, SET_SLEEP}));

static LR1110 *replying_radio = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static void reply_to_packet(const ByteView &packet, const float & /*rssi*/, const float & /*snr*/) {
  received.emplace_back(packet.begin(), packet.end());
  EXPECT_EQ(replying_radio->transmit_packet(packet.data(), packet.size()), LR1110Error::LR1110_ERROR_NONE);
}

class LR1110ModeAfterReply : public ::testing::TestWithParam<ModeCase> {};

// A reply sent from on_packet while the mode changes does not keep the radio from the mode asked for
TEST_P(LR1110ModeAfterReply, SetsTheRequestedMode) {
  received.clear();
  RadioHardware hw;
  replying_radio = &hw.radio;
  hw.radio.set_on_packet(reply_to_packet);
  hw.radio.call();
  ASSERT_FALSE(hw.radio.is_failed());
  hw.irq = IRQ_RX_DONE;
  (hw.radio.*GetParam().change)();
  EXPECT_EQ(received, (std::vector<std::vector<uint8_t>>{hw.packet}));
  EXPECT_EQ(hw.last_mode, GetParam().mode_command);
}

INSTANTIATE_TEST_SUITE_P(RxStandbySleep, LR1110ModeAfterReply,
                         ::testing::Values(ModeCase{&LR1110::set_mode_rx, SET_RX},
                                           ModeCase{&LR1110::set_mode_standby, SET_STANDBY},
                                           ModeCase{&LR1110::set_mode_sleep, SET_SLEEP}));

}  // namespace esphome::lr1110::testing
