#include <gtest/gtest.h>
#include <algorithm>
#include <functional>
#include <string>
#include <vector>
#include "esphome/components/logger/logger.h"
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
// The scheduler starts an interval after a random share of at most half its period
static constexpr uint32_t MAX_INTERVAL_OFFSET_MS = RECONFIGURE_INTERVAL_MS / 2;
static constexpr uint32_t BUSY_TIMEOUT_MS = 100;
static constexpr uint32_t IRQ_TX_DONE = 1UL << 2;
static constexpr uint32_t IRQ_RX_DONE = 1UL << 3;
static constexpr uint32_t IRQ_HEADER_ERROR = 1UL << 6;
static constexpr uint32_t IRQ_CRC_ERROR = 1UL << 7;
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
        this->resets++;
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
    // The reconfigure interval (id 0) and the receive check (id 1) must not outlive the radio
    App.scheduler.cancel_interval(&this->radio, uint32_t{0});
    App.scheduler.cancel_timeout(&this->radio, uint32_t{1});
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
  // SET_SLEEP was the last window; any later window, such as the wake-up, wakes the radio
  bool asleep{false};
  // A query the radio answers with CMD_FAIL
  uint16_t rejected_query{0};
  // The radio reset by itself and refuses SET_RX until it is configured again
  bool configuration_lost{false};
  // The radio refuses SET_RX even after it is configured again
  bool refuse_rx{false};
  // BUSY goes high at SET_RX, as while the TCXO starts, until the test lowers it
  bool busy_after_rx{false};
  // SET_TX never reports the end of the send
  bool tx_fails{false};
  uint32_t resets{0};
  // When the radio last accepted SET_RX
  uint32_t rx_time{0};

 protected:
  void end_window_() {
    if (this->answering_ != 0 || this->window_.size() < 2)
      return;
    const uint16_t opcode = encode_uint16(this->window_[0], this->window_[1]);
    this->asleep = opcode == SET_SLEEP;
    switch (opcode) {
      case GET_VERSION:
      case GET_ERRORS:
      case GET_RX_BUFFER_STATUS:
      case GET_PACKET_STATUS:
        this->pending_query_ = opcode;
        break;
      case READ_BUFFER:
        EXPECT_EQ(this->window_[2], RX_BUFFER_START);
        this->read_length_ = this->window_[3];
        this->pending_query_ = opcode;
        break;
      case SET_DIO_IRQ_PARAMS:
        this->irq_mask = be32(this->window_, 2);
        break;
      case CLEAR_IRQ:
        this->irq &= ~be32(this->window_, 2);
        break;
      case SET_RX:
        if (this->configuration_lost || this->refuse_rx) {
          this->irq |= IRQ_COMMAND_ERROR;
          break;
        }
        this->busy.level = this->busy_after_rx;
        this->last_mode = opcode;
        this->rx_time = millis();
        break;
      case SET_SLEEP:
      case SET_STANDBY:
        this->last_mode = opcode;
        break;
      case SET_TX:
        if (!this->tx_fails)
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
    // Like a radio that may reject a read of no bytes
    const bool rejected =
        this->answering_ == this->rejected_query || (this->answering_ == READ_BUFFER && this->read_length_ == 0);
    if (pos == 0)
      return rejected ? STAT1_CMD_FAIL : STAT1_CMD_DAT;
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
  uint8_t read_length_{0};
  bool selected_{false};
  uint8_t bit_{0};
  uint8_t byte_{0};
};

// Runs the scheduler for this long
static void run_for(uint32_t ms) {
  const uint32_t start = millis();
  while (millis() - start < ms) {
    delay(10);
    App.scheduler.call(millis());
  }
}

// Runs the scheduler until done() or the time is up; returns done()
static bool run_until(const std::function<bool()> &done, uint32_t max_ms) {
  const uint32_t start = millis();
  while (!done() && millis() - start < max_ms) {
    delay(10);
    App.scheduler.call(millis());
  }
  return done();
}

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
  run_for(2 * BUSY_TIMEOUT_MS);
  EXPECT_TRUE(hw.radio.status_has_warning());
  run_for(MAX_INTERVAL_OFFSET_MS + 2 * BUSY_TIMEOUT_MS);
  EXPECT_EQ(hw.last_mode, SET_RX);
  EXPECT_FALSE(hw.radio.status_has_warning());
}

// A radio that keeps refusing SET_RX is configured again once per interval, not sooner
TEST(LR1110Errors, RefusedReceiveRetriesOncePerInterval) {
  RadioHardware hw;
  hw.radio.call();
  ASSERT_FALSE(hw.radio.is_failed());
  hw.refuse_rx = true;
  hw.radio.set_mode_rx();
  // setup() reset the radio once; the first retry resets it again
  ASSERT_TRUE(run_until([&hw]() { return hw.resets == 2; }, MAX_INTERVAL_OFFSET_MS + 2 * BUSY_TIMEOUT_MS));
  // A new interval would start again within its random first share
  run_for(MAX_INTERVAL_OFFSET_MS + 2 * BUSY_TIMEOUT_MS);
  EXPECT_EQ(hw.resets, 2u);
  run_for(RECONFIGURE_INTERVAL_MS - MAX_INTERVAL_OFFSET_MS);
  EXPECT_EQ(hw.resets, 3u);
  EXPECT_TRUE(hw.radio.status_has_warning());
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

using ReturnToReceive = void (*)(LR1110 &);

static void set_rx(LR1110 &radio) { radio.set_mode_rx(); }

static void send_from_receive(LR1110 &radio) {
  static constexpr uint8_t DATA[1] = {0x42};
  EXPECT_EQ(radio.transmit_packet(DATA, sizeof(DATA)), LR1110Error::LR1110_ERROR_NONE);
}

class LR1110ReceiveCheck : public ::testing::TestWithParam<ReturnToReceive> {};

// SET_RX keeps the radio busy while the TCXO starts; going back to receive does not wait for it
TEST_P(LR1110ReceiveCheck, DoesNotWaitForTheRadio) {
  RadioHardware hw;
  hw.radio.call();
  ASSERT_FALSE(hw.radio.is_failed());
  hw.busy_after_rx = true;
  const uint32_t start = millis();
  GetParam()(hw.radio);
  EXPECT_LT(millis() - start, BUSY_TIMEOUT_MS / 2);
  EXPECT_FALSE(hw.radio.status_has_warning());
  // The radio is checked once it is ready
  hw.busy.level = false;
  run_for(2 * BUSY_TIMEOUT_MS);
  EXPECT_EQ(hw.last_mode, SET_RX);
  EXPECT_FALSE(hw.radio.status_has_warning());
}

INSTANTIATE_TEST_SUITE_P(SetRxAndSend, LR1110ReceiveCheck, ::testing::Values(&set_rx, &send_from_receive));

// A TCXO that starts in 200 ms: 32 steps per millisecond
static constexpr uint32_t TCXO_MS = 200;
static constexpr uint32_t TCXO_BUSY_TIMEOUT_MS = BUSY_TIMEOUT_MS + TCXO_MS;
static constexpr uint32_t BUSY_UNTIL_RESET = UINT32_MAX;

struct BusyAtCheckCase {
  // How long BUSY stays high after SET_RX, as while a newer SET_RX starts the TCXO
  uint32_t busy_ms;
  // IRQ_COMMAND_ERROR when the radio refused SET_RX
  uint32_t irq;
  bool expect_warning;
  // Whether the check blocks the loop to wait for BUSY
  bool expect_wait;
};

class LR1110BusyAtCheck : public ::testing::TestWithParam<BusyAtCheckCase> {};

// A receive check that finds the radio busy looks again later instead of waiting, up to its limit
TEST_P(LR1110BusyAtCheck, LooksAgainWithoutWaiting) {
  RadioHardware hw;
  hw.radio.set_tcxo(0, TCXO_MS * 32);
  hw.radio.call();
  ASSERT_FALSE(hw.radio.is_failed());
  hw.radio.set_mode_rx();
  const uint32_t rx_time = millis();
  const uint32_t busy_ms = GetParam().busy_ms;
  hw.busy.on_read = [&hw, rx_time, busy_ms]() { return hw.resets == 1 && millis() - rx_time < busy_ms; };
  hw.irq |= GetParam().irq;
  uint32_t longest = 0;
  while (!hw.radio.status_has_warning() && millis() - rx_time < 3 * TCXO_BUSY_TIMEOUT_MS + TCXO_MS) {
    delay(10);
    const uint32_t before = millis();
    App.scheduler.call(before);
    longest = std::max(longest, millis() - before);
  }
  EXPECT_EQ(hw.radio.status_has_warning(), GetParam().expect_warning);
  EXPECT_EQ(longest >= BUSY_TIMEOUT_MS / 2, GetParam().expect_wait) << longest << " ms";
}

INSTANTIATE_TEST_SUITE_P(ReadyRefusedStuck, LR1110BusyAtCheck,
                         ::testing::Values(BusyAtCheckCase{TCXO_BUSY_TIMEOUT_MS + TCXO_MS / 2, 0, false, false},
                                           BusyAtCheckCase{TCXO_BUSY_TIMEOUT_MS + TCXO_MS / 2, IRQ_COMMAND_ERROR, true,
                                                           false},
                                           BusyAtCheckCase{BUSY_UNTIL_RESET, 0, true, true}));

class LR1110BusyAtSend : public ::testing::TestWithParam<ModeChange> {};

// A send that finds BUSY stuck high waits for it once, not again at its first command
TEST_P(LR1110BusyAtSend, WaitsOnce) {
  RadioHardware hw;
  hw.radio.call();
  ASSERT_FALSE(hw.radio.is_failed());
  (hw.radio.*GetParam())();
  hw.busy.level = true;
  static constexpr uint8_t DATA[1] = {0x42};
  const uint32_t start = millis();
  EXPECT_EQ(hw.radio.transmit_packet(DATA, sizeof(DATA)), LR1110Error::LR1110_ERROR_COMMAND);
  EXPECT_LT(millis() - start, BUSY_TIMEOUT_MS * 3 / 2);
  EXPECT_TRUE(hw.radio.status_has_warning());
}

INSTANTIATE_TEST_SUITE_P(RxStandby, LR1110BusyAtSend,
                         ::testing::Values(&LR1110::set_mode_rx, &LR1110::set_mode_standby));

class LR1110PacketLength : public ::testing::TestWithParam<std::vector<uint8_t>> {};

// Every payload length is delivered; a packet without payload is not read, which a radio may reject
TEST_P(LR1110PacketLength, DeliversThePacket) {
  received.clear();
  RadioHardware hw;
  hw.radio.set_on_packet(on_packet);
  hw.radio.call();
  ASSERT_FALSE(hw.radio.is_failed());
  hw.packet = GetParam();
  hw.irq = IRQ_RX_DONE;
  hw.radio.loop();
  EXPECT_EQ(received, (std::vector<std::vector<uint8_t>>{hw.packet}));
  EXPECT_FALSE(hw.radio.status_has_warning());
}

INSTANTIATE_TEST_SUITE_P(EmptyShortLongest, LR1110PacketLength,
                         ::testing::Values(std::vector<uint8_t>{}, std::vector<uint8_t>{0x11},
                                           std::vector<uint8_t>(LR1110_MAX_PACKET_SIZE, 0x5A)));

static constexpr uint8_t SEND_DATA[1] = {0x42};

using Action = void (*)(RadioHardware &);

static void receive_packet(RadioHardware &hw) {
  hw.irq = IRQ_RX_DONE;
  hw.radio.loop();
  EXPECT_EQ(received, (std::vector<std::vector<uint8_t>>{hw.packet}));
}

static void send_packet(RadioHardware &hw) {
  EXPECT_EQ(hw.radio.transmit_packet(SEND_DATA, sizeof(SEND_DATA)), LR1110Error::LR1110_ERROR_NONE);
}

static void change_to_standby(RadioHardware &hw) {
  hw.radio.set_mode_standby();
  EXPECT_EQ(hw.last_mode, SET_STANDBY);
}

class LR1110AfterWake : public ::testing::TestWithParam<Action> {};

// Right after sleep and set_mode_rx, before the receive check runs, the radio already counts as awake
TEST_P(LR1110AfterWake, WorksBeforeTheReceiveCheck) {
  received.clear();
  RadioHardware hw;
  hw.radio.set_on_packet(on_packet);
  hw.radio.call();
  ASSERT_FALSE(hw.radio.is_failed());
  hw.radio.set_mode_sleep();
  ASSERT_EQ(hw.last_mode, SET_SLEEP);
  hw.radio.set_mode_rx();
  ASSERT_EQ(hw.last_mode, SET_RX);
  GetParam()(hw);
  run_for(2 * BUSY_TIMEOUT_MS);
  EXPECT_FALSE(hw.radio.status_has_warning());
}

INSTANTIATE_TEST_SUITE_P(ReceiveSendStandby, LR1110AfterWake,
                         ::testing::Values(&receive_packet, &send_packet, &change_to_standby));

static void refuse_receive(RadioHardware &hw) {
  hw.configuration_lost = true;
  hw.radio.set_mode_rx();
  // Found by the receive check. Waiting longer could let the recovery run before the test looks at the warning.
  run_until([&hw]() { return hw.radio.status_has_warning(); }, 2 * BUSY_TIMEOUT_MS);
}

static void fail_send(RadioHardware &hw) {
  hw.tx_fails = true;
  EXPECT_EQ(hw.radio.transmit_packet(SEND_DATA, sizeof(SEND_DATA)), LR1110Error::LR1110_ERROR_TIMEOUT);
  hw.tx_fails = false;
}

static void reject_packet_read(RadioHardware &hw) {
  hw.rejected_query = GET_RX_BUFFER_STATUS;
  hw.irq = IRQ_RX_DONE;
  hw.radio.loop();
  hw.rejected_query = 0;
}

static void report_radio_error(RadioHardware &hw) {
  hw.irq = IRQ_COMMAND_ERROR;
  hw.radio.loop();
}

static void stick_busy(RadioHardware &hw) {
  hw.busy.level = true;
  hw.radio.set_mode_rx();
  hw.busy.level = false;
}

class LR1110EveryFailure : public ::testing::TestWithParam<Action> {};

// Every failure that sets the warning also starts the recovery, which configures the radio again
TEST_P(LR1110EveryFailure, StartsTheRecovery) {
  RadioHardware hw;
  hw.radio.call();
  ASSERT_FALSE(hw.radio.is_failed());
  // Cleared first: the recovery may start at once, as the scheduler picks the start of its interval at random
  hw.last_mode = 0;
  GetParam()(hw);
  EXPECT_TRUE(hw.radio.status_has_warning());
  run_for(MAX_INTERVAL_OFFSET_MS + 3 * BUSY_TIMEOUT_MS);
  EXPECT_EQ(hw.resets, 2u);
  EXPECT_EQ(hw.last_mode, SET_RX);
  EXPECT_FALSE(hw.radio.status_has_warning());
}

INSTANTIATE_TEST_SUITE_P(Failures, LR1110EveryFailure,
                         ::testing::Values(&refuse_receive, &fail_send, &reject_packet_read, &report_radio_error,
                                           &stick_busy));

static void receive_header_error(RadioHardware &hw) {
  hw.irq = IRQ_HEADER_ERROR;
  hw.radio.loop();
}

static void set_rx_again(RadioHardware &hw) { hw.radio.set_mode_rx(); }

// Repeats action() every gap_ms while the scheduler runs, until done() or the time is up; returns done()
static bool repeat_until(RadioHardware &hw, Action action, uint32_t gap_ms, const std::function<bool()> &done,
                         uint32_t max_ms) {
  const uint32_t start = millis();
  while (!done() && millis() - start < max_ms) {
    action(hw);
    delay(gap_ms);
    App.scheduler.call(millis());
  }
  return done();
}

struct CallsAfterRecoveryCase {
  Action action;
  // How long BUSY stays high after each SET_RX, so that the next call waits for it
  uint32_t tcxo_ms;
  uint32_t gap_ms;
  uint32_t clear_within_ms;
};

class LR1110CallsAfterRecovery : public ::testing::TestWithParam<CallsAfterRecoveryCase> {};

// Calls that each go back to receive, coming faster than the receive check waits, do not put the check off:
// the warning clears and the working radio is not configured again
TEST_P(LR1110CallsAfterRecovery, ClearTheWarning) {
  const CallsAfterRecoveryCase &param = GetParam();
  RadioHardware hw;
  hw.radio.set_tcxo(0, param.tcxo_ms * 32);
  hw.radio.call();
  ASSERT_FALSE(hw.radio.is_failed());
  fail_send(hw);
  ASSERT_TRUE(hw.radio.status_has_warning());
  // The recovery configured the radio and went back to receive; its check now waits
  ASSERT_TRUE(run_until([&hw]() { return hw.resets == 2; }, MAX_INTERVAL_OFFSET_MS + 2 * BUSY_TIMEOUT_MS));
  hw.busy.on_read = [&hw, tcxo_ms = param.tcxo_ms]() { return millis() - hw.rx_time < tcxo_ms; };
  EXPECT_TRUE(repeat_until(
      hw, param.action, param.gap_ms, [&hw]() { return !hw.radio.status_has_warning(); }, param.clear_within_ms));
  repeat_until(hw, param.action, param.gap_ms, []() { return false; }, RECONFIGURE_INTERVAL_MS);
  EXPECT_EQ(hw.resets, 2u);
  EXPECT_FALSE(hw.radio.status_has_warning());
}

// With the slowest TCXO each call waits for the SET_RX of the one before, so the check gets few loop turns.
// It still ends within the time the check allows: BUSY timeout and two TCXO starts, plus a margin.
static constexpr uint32_t SLOW_TCXO_MS = 500;
static constexpr uint32_t SLOW_TCXO_CLEAR_MS = 3 * BUSY_TIMEOUT_MS + 2 * SLOW_TCXO_MS;
INSTANTIATE_TEST_SUITE_P(SendSetRxHeaderError, LR1110CallsAfterRecovery,
                         ::testing::Values(CallsAfterRecoveryCase{&send_packet, 0, 20, 2 * BUSY_TIMEOUT_MS},
                                           CallsAfterRecoveryCase{&set_rx_again, 0, 20, 2 * BUSY_TIMEOUT_MS},
                                           CallsAfterRecoveryCase{&receive_header_error, 0, 20, 2 * BUSY_TIMEOUT_MS},
                                           CallsAfterRecoveryCase{&send_packet, SLOW_TCXO_MS, 20, SLOW_TCXO_CLEAR_MS},
                                           CallsAfterRecoveryCase{&send_packet, SLOW_TCXO_MS, 50, SLOW_TCXO_CLEAR_MS},
                                           CallsAfterRecoveryCase{&set_rx_again, SLOW_TCXO_MS, 20, SLOW_TCXO_CLEAR_MS},
                                           CallsAfterRecoveryCase{&set_rx_again, SLOW_TCXO_MS, 50,
                                                                  SLOW_TCXO_CLEAR_MS}));

class LR1110SleepFromLog : public ::testing::TestWithParam<uint32_t> {};

// A logger callback that puts the radio to sleep on the line about a damaged packet leaves it asleep
TEST_P(LR1110SleepFromLog, StaysAsleep) {
  logger::Logger *const previous = logger::global_logger;
  logger::Logger log{0};
  log.pre_setup();
  log.set_log_level(ESPHOME_LOG_LEVEL_DEBUG);
  RadioHardware hw;
  hw.radio.call();
  ASSERT_FALSE(hw.radio.is_failed());
  bool slept = false;
  log.add_log_callback([&hw, &slept](uint8_t, const char *, const char *message, size_t len) {
    if (!slept && std::string(message, len).find("Damaged packet") != std::string::npos) {
      slept = true;
      hw.radio.set_mode_sleep();
    }
  });
  hw.irq = GetParam();
  hw.radio.loop();
  logger::global_logger = previous;
  EXPECT_TRUE(slept);
  EXPECT_TRUE(hw.asleep);
  EXPECT_EQ(hw.irq, 0u);
  EXPECT_FALSE(hw.radio.status_has_warning());
}

INSTANTIATE_TEST_SUITE_P(CrcHeaderBoth, LR1110SleepFromLog,
                         ::testing::Values(IRQ_CRC_ERROR, IRQ_HEADER_ERROR, IRQ_CRC_ERROR | IRQ_HEADER_ERROR,
                                           IRQ_RX_DONE | IRQ_CRC_ERROR));

}  // namespace esphome::lr1110::testing
