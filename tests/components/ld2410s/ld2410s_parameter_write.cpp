#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <tuple>
#include <vector>
#include <gtest/gtest.h>
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/ld2410s/ld2410s.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/uart/uart_component.h"
#include "esphome/core/application.h"

#if !defined(USE_LD2410S_PARAMETERS) || !defined(USE_LD2410S_VERSION)
#error "tests/components/ld2410s/number/__init__.py must define the LD2410S features"
#endif

namespace esphome::ld2410s::testing {

// Vectors, so EXPECT_EQ prints both command lists on a mismatch
static const std::vector<uint16_t> INIT_COMMANDS = {0x00FF, 0x0000,
#ifdef USE_LD2410S_SERIAL_NUMBER
                                                    0x0011,
#endif
                                                    0x0071,
#ifdef USE_LD2410S_THRESHOLDS
                                                    0x0073, 0x0075, 0x0077, 0x0079,
#endif
                                                    0x007A, 0x00FE};
static const std::vector<uint16_t> WRITE_COMMANDS = {0x00FF, 0x0070, 0x0071, 0x00FE};
static const std::vector<uint16_t> CONFIG_MODE_ON = {0x00FF};
static constexpr uint32_t STEP_MS = 300;
static constexpr uint32_t WRITE_DELAY_MS = 1000;  // after the last change
// 0x0070 frame: 4 header + 2 length + 2 command + one 2-byte key and 4-byte value per parameter + 4 footer
static constexpr size_t WRITE_FRAME_SIZE = 48
#ifdef USE_LD2410S_WAKE_UP_EXTENSION
                                           + 6
#endif
#ifdef USE_LD2410S_ABSENCE_CHECK
                                           + 6
#endif
#ifdef USE_LD2410S_CALIBRATION_FACTORS
                                           + 12
#endif
    ;
static constexpr size_t MAX_DISTANCE_VALUE_POS = 16;
static constexpr size_t NO_DELAY_VALUE_POS = 22;
// Init far from the wrap, across it, and ending just before it: the init passes put the last acknowledgement at
// 0xFFFFFF00, so the write delay after a change made then crosses the wrap
static constexpr uint32_t START_FAR_FROM_WRAP = 4000;  // past the wait after power-on
static constexpr uint32_t START_ACROSS_WRAP = 0xFFFFFC00;
static constexpr uint32_t START_GAP_ACROSS_WRAP = 0xFFFFF474;

// Acknowledges every command in the layout ld2410s.cpp parses; a fixture, not a hardware claim
class FakeUART : public uart::UARTComponent {
 public:
  void write_array(const uint8_t *data, size_t len) override {
    const uint16_t command = static_cast<uint16_t>(data[6] | (data[7] << 8));
    this->commands.push_back(command);
    this->frames.emplace_back(data, data + len);
    if (this->silent)
      return;
    std::vector<uint8_t> payload = {data[6], static_cast<uint8_t>(data[7] | 0x01),
                                    static_cast<uint8_t>(command == this->reject ? 0x01 : 0x00), 0x00};
    if (command == this->wake_on) {  // the module slept: it answers as if 0xFF had been sent
      if (!this->wake_always)
        this->wake_on = 0xFFFF;
      payload = {0xFF, 0x01, 0x00, 0x00, 0x03, 0x00, 0x80, 0x00};
    }
    // Six 32-bit values, each within a byte: nearest gate 1, farthest gate 8, no delay 10 s, 2 Hz and 2 Hz, speed 5
    if (command == 0x0071 && payload[0] == 0x71) {
      payload.insert(payload.end(), {1, 0, 0, 0, 8, 0, 0, 0, 10, 0, 0, 0, 20, 0, 0, 0, 20, 0, 0, 0, 5, 0, 0, 0});
#ifdef USE_LD2410S_WAKE_UP_EXTENSION
      payload.insert(payload.end(), {4, 0, 0, 0});
#endif
#ifdef USE_LD2410S_ABSENCE_CHECK
      payload.insert(payload.end(), {6, 0, 0, 0});
#endif
#ifdef USE_LD2410S_CALIBRATION_FACTORS
      payload.insert(payload.end(), {2, 0, 0, 0, 1, 0, 0, 0});
#endif
      if (this->out_of_range)
        payload[5] = 1;  // the nearest gate no longer fits a byte
    }
    if (command >= 0x0073 && command <= 0x0079 && (command & 1) != 0 && payload[0] == data[6]) {
      // 16 gate thresholds: trigger 50 + gate, confirm 45 + gate, hold 40 + gate, still 30 + gate
      static constexpr uint8_t BASES[] = {50, 45, 40, 30};
      for (uint8_t gate = 0; gate < 16; gate++)
        payload.insert(payload.end(), {static_cast<uint8_t>(BASES[(command - 0x0073) / 2] + gate), 0, 0, 0});
      if (this->threshold_out_of_range)
        payload[5] = 1;  // gate 0 no longer fits a byte
    }
    if (command == 0x0011 && payload[0] == 0x11) {  // 16-bit length, then the serial number bytes
      payload.insert(payload.end(), {static_cast<uint8_t>(this->serial.size()), 0});
      payload.insert(payload.end(), this->serial.begin(), this->serial.end());
    }
    if (command == 0x0000 && payload[0] == 0x00) {  // device type and three version words
      payload.insert(payload.end(), size_t{4}, uint8_t{0});
      for (uint8_t part : this->firmware)
        payload.insert(payload.end(), {part, 0});
    }
    std::vector<uint8_t> frame = {0xFD, 0xFC, 0xFB, 0xFA, static_cast<uint8_t>(payload.size()), 0x00};
    frame.insert(frame.end(), payload.begin(), payload.end());
    frame.insert(frame.end(), {0x04, 0x03, 0x02, 0x01});
    this->queue(frame);
  }
  void queue(const std::vector<uint8_t> &bytes) { this->rx_.insert(this->rx_.end(), bytes.begin(), bytes.end()); }
  bool read_array(uint8_t *data, size_t len) override {
    if (this->rx_.size() - this->pos_ < len)
      return false;
    std::copy_n(this->rx_.begin() + this->pos_, len, data);
    this->pos_ += len;
    return true;
  }
  size_t available() override { return this->rx_.size() - this->pos_; }
  bool peek_byte(uint8_t *data) override { return false; }
  uart::UARTFlushResult flush() override { return uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS; }
  void check_logger_conflict() override {}
#if defined(USE_ESP8266) || defined(USE_ESP32)
  void load_settings(bool dump_config) override {}
#endif

  std::vector<uint16_t> commands;
  std::vector<std::vector<uint8_t>> frames;
  uint16_t wake_on{0xFFFF};            // a command answered once with the wake-up acknowledgement
  bool wake_always{false};             // ... or every time
  bool silent{false};                  // a module that locked up answers nothing
  bool out_of_range{false};            // the parameter read answers a value that does not fit a byte
  bool threshold_out_of_range{false};  // ... and so do the threshold reads
  uint8_t firmware[3]{1, 1, 1};
  std::vector<uint8_t> serial{'I', 'C', 'L', '_', 'L', 'P', 0, 0};  // an empty serial number page
  uint16_t reject{0xFFFF};                                          // a command acknowledged with an error status

 protected:
  std::vector<uint8_t> rx_;
  size_t pos_{0};
};

class LD2410SWriteTest : public ::testing::Test {
 public:
  LD2410SWriteTest() { this->radar_.set_uart_parent(&this->uart_); }

 protected:
  void loop_at_(uint32_t now) {
    LoopBlockingGuard guard{nullptr, nullptr, now};
    this->radar_.loop();
  }
  // Runs init until the configuration-mode-off acknowledgement is taken; returns the time it stopped at
  uint32_t run_init_(uint32_t now) {
    for (int pass = 0; pass < 30; pass++, now += STEP_MS) {
      this->loop_at_(now);
      if (!this->uart_.commands.empty() && this->uart_.commands.back() == 0x00FE && this->uart_.available() == 0)
        break;
    }
    return now;
  }
  // Runs init, then queues one change
  void finish_init_(uint32_t now) {
    now = this->run_init_(now);
    ASSERT_EQ(this->uart_.commands, INIT_COMMANDS);
    ASSERT_EQ(this->uart_.available(), 0u);
    ASSERT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_NO_DELAY, 30));
    this->acked_ = now;
    this->sent_ = this->uart_.commands.size();
  }
  // Loops every 300 ms with a short data frame before each pass, so the link check never restarts init
  std::vector<uint16_t> write_from_(uint32_t now, int passes) {
    for (int pass = 0; pass < passes; pass++, now += STEP_MS) {
      this->uart_.queue({0x6E, 0x02, 0x64, 0x00, 0x62});
      this->loop_at_(now);
    }
    return {this->uart_.commands.begin() + this->sent_, this->uart_.commands.end()};
  }
  void check_waits_for_gap_(uint32_t start, uint32_t elapsed) {
    this->finish_init_(start);
    if (::testing::Test::HasFatalFailure())
      return;
    EXPECT_TRUE(this->write_from_(this->acked_ + elapsed, 1).empty());
    EXPECT_EQ(this->write_from_(this->acked_ + WRITE_DELAY_MS, 1), CONFIG_MODE_ON);
    EXPECT_EQ(this->write_from_(this->acked_ + WRITE_DELAY_MS + STEP_MS, 8), WRITE_COMMANDS);
  }
  void check_starts_on_first_pass_(uint32_t start, uint32_t elapsed) {
    this->finish_init_(start);
    if (::testing::Test::HasFatalFailure())
      return;
    const uint32_t now = this->acked_ + elapsed;
    EXPECT_EQ(this->write_from_(now, 1), CONFIG_MODE_ON);
    // The write, not a re-init (which would send 0000 next)
    ASSERT_EQ(this->write_from_(now + STEP_MS, 8), WRITE_COMMANDS);
    const auto &frame = this->uart_.frames[this->sent_ + 1];
    ASSERT_EQ(frame.size(), WRITE_FRAME_SIZE);
    EXPECT_EQ(frame[NO_DELAY_VALUE_POS], 30);
    EXPECT_EQ(frame[MAX_DISTANCE_VALUE_POS], 8);  // the module's own value, read during init
  }

  FakeUART uart_;
  LD2410SComponent radar_;
  uint32_t acked_{0};
  size_t sent_{0};
};

// Time since the change is inside the write delay: nothing is sent until it ends
class LD2410SGapTest : public LD2410SWriteTest {};
// Time since the change is at or past the write delay, up to the full 32-bit range
class LD2410SStartTest : public LD2410SWriteTest {};

TEST_F(LD2410SGapTest, FarFromWrapElapsed0) { this->check_waits_for_gap_(START_FAR_FROM_WRAP, 0); }
TEST_F(LD2410SGapTest, FarFromWrapElapsed100) { this->check_waits_for_gap_(START_FAR_FROM_WRAP, 100); }
TEST_F(LD2410SGapTest, FarFromWrapElapsed999) { this->check_waits_for_gap_(START_FAR_FROM_WRAP, 999); }
TEST_F(LD2410SGapTest, AcrossWrapElapsed0) { this->check_waits_for_gap_(START_ACROSS_WRAP, 0); }
TEST_F(LD2410SGapTest, AcrossWrapElapsed100) { this->check_waits_for_gap_(START_ACROSS_WRAP, 100); }
TEST_F(LD2410SGapTest, AcrossWrapElapsed999) { this->check_waits_for_gap_(START_ACROSS_WRAP, 999); }
TEST_F(LD2410SGapTest, GapAcrossWrapElapsed0) { this->check_waits_for_gap_(START_GAP_ACROSS_WRAP, 0); }
TEST_F(LD2410SGapTest, GapAcrossWrapElapsed100) { this->check_waits_for_gap_(START_GAP_ACROSS_WRAP, 100); }
TEST_F(LD2410SGapTest, GapAcrossWrapElapsed999) { this->check_waits_for_gap_(START_GAP_ACROSS_WRAP, 999); }

TEST_F(LD2410SStartTest, FarFromWrapGapEnd) { this->check_starts_on_first_pass_(START_FAR_FROM_WRAP, 1000); }
TEST_F(LD2410SStartTest, FarFromWrapGapEndPlus1) { this->check_starts_on_first_pass_(START_FAR_FROM_WRAP, 1001); }
TEST_F(LD2410SStartTest, FarFromWrapHalfRangeMinus1) {
  this->check_starts_on_first_pass_(START_FAR_FROM_WRAP, 0x800003E7);
}
TEST_F(LD2410SStartTest, FarFromWrapHalfRange) { this->check_starts_on_first_pass_(START_FAR_FROM_WRAP, 0x800003E8); }
TEST_F(LD2410SStartTest, FarFromWrapThreeQuarterRange) {
  this->check_starts_on_first_pass_(START_FAR_FROM_WRAP, 0xC0000000);
}
TEST_F(LD2410SStartTest, FarFromWrapFullRange) { this->check_starts_on_first_pass_(START_FAR_FROM_WRAP, 0xFFFFFFFF); }
TEST_F(LD2410SStartTest, AcrossWrapGapEnd) { this->check_starts_on_first_pass_(START_ACROSS_WRAP, 1000); }
TEST_F(LD2410SStartTest, AcrossWrapGapEndPlus1) { this->check_starts_on_first_pass_(START_ACROSS_WRAP, 1001); }
TEST_F(LD2410SStartTest, AcrossWrapHalfRangeMinus1) {
  this->check_starts_on_first_pass_(START_ACROSS_WRAP, 0x800003E7);
}
TEST_F(LD2410SStartTest, AcrossWrapHalfRange) { this->check_starts_on_first_pass_(START_ACROSS_WRAP, 0x800003E8); }
TEST_F(LD2410SStartTest, AcrossWrapThreeQuarterRange) {
  this->check_starts_on_first_pass_(START_ACROSS_WRAP, 0xC0000000);
}
TEST_F(LD2410SStartTest, AcrossWrapFullRange) { this->check_starts_on_first_pass_(START_ACROSS_WRAP, 0xFFFFFFFF); }
TEST_F(LD2410SStartTest, GapAcrossWrapGapEnd) { this->check_starts_on_first_pass_(START_GAP_ACROSS_WRAP, 1000); }
TEST_F(LD2410SStartTest, GapAcrossWrapGapEndPlus1) { this->check_starts_on_first_pass_(START_GAP_ACROSS_WRAP, 1001); }
TEST_F(LD2410SStartTest, GapAcrossWrapHalfRangeMinus1) {
  this->check_starts_on_first_pass_(START_GAP_ACROSS_WRAP, 0x800003E7);
}
TEST_F(LD2410SStartTest, GapAcrossWrapHalfRange) {
  this->check_starts_on_first_pass_(START_GAP_ACROSS_WRAP, 0x800003E8);
}
TEST_F(LD2410SStartTest, GapAcrossWrapThreeQuarterRange) {
  this->check_starts_on_first_pass_(START_GAP_ACROSS_WRAP, 0xC0000000);
}
TEST_F(LD2410SStartTest, GapAcrossWrapFullRange) {
  this->check_starts_on_first_pass_(START_GAP_ACROSS_WRAP, 0xFFFFFFFF);
}

// A short data frame inside a bad command frame inside a bad data frame is still read, so the link holds
TEST_F(LD2410SWriteTest, FrameInsideTwoNestedBadFramesKeepsTheLink) {
  const uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  ASSERT_EQ(this->uart_.commands, INIT_COMMANDS);
  ASSERT_FALSE(this->radar_.status_has_warning());
  std::vector<uint8_t> bytes = {0xF4, 0xF3, 0xF2, 0xF1, 0x20, 0x00, 0xFD, 0xFC, 0xFB, 0xFA, 0x07, 0x00};
  bytes.insert(bytes.end(), {0x6E, 0x02, 0x64, 0x00, 0x62});
  bytes.resize(42, 0x00);
  this->uart_.queue(bytes);
  this->loop_at_(now + 3000);
  this->loop_at_(now + 6000);
  EXPECT_FALSE(this->radar_.status_has_warning());
}

// A range whose nearest gate is not below its farthest gate is refused before anything is written
TEST_F(LD2410SWriteTest, DistanceRangeMustStayOrdered) {
  const uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  ASSERT_EQ(this->uart_.commands, INIT_COMMANDS);  // the module has gates 1 to 8
  this->sent_ = this->uart_.commands.size();
  EXPECT_FALSE(this->radar_.set_parameter(Parameter::PARAMETER_MAX_DISTANCE, 1));
  EXPECT_FALSE(this->radar_.set_parameter(Parameter::PARAMETER_MIN_DISTANCE, 8));
  EXPECT_TRUE(this->write_from_(now + STEP_MS, 6).empty());
  EXPECT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_MIN_DISTANCE, 7));
}

// The status frequency must be a whole multiple of the distance frequency, so a measurement in presence comes
// exactly every status / distance reports; values are tenths of a hertz, the module has 20 and 20
TEST_F(LD2410SWriteTest, ReportingFrequenciesMustDivide) {
  const uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  ASSERT_EQ(this->uart_.commands, INIT_COMMANDS);
  this->sent_ = this->uart_.commands.size();
  EXPECT_FALSE(this->radar_.set_parameter(Parameter::PARAMETER_DISTANCE_FREQUENCY, 40));  // above the status
  EXPECT_FALSE(this->radar_.set_parameter(Parameter::PARAMETER_STATUS_FREQUENCY, 30));    // not a multiple of 20
  EXPECT_FALSE(this->radar_.set_parameter(Parameter::PARAMETER_STATUS_FREQUENCY, 10));    // below the distance
  EXPECT_TRUE(this->write_from_(now + STEP_MS, 6).empty());
  EXPECT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_STATUS_FREQUENCY, 60));
  EXPECT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_DISTANCE_FREQUENCY, 30));
}

// 0.5 Hz, which the warning names when a pair does not divide, fits every status frequency the number offers
TEST_F(LD2410SWriteTest, HalfHertzDistanceFitsEveryStatusFrequency) {
  this->run_init_(START_FAR_FROM_WRAP);
  ASSERT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_DISTANCE_FREQUENCY, 5));
  for (uint8_t status = 5; status <= 80; status += 5)
    EXPECT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_STATUS_FREQUENCY, status));
}

// After power-on the module ignores commands for 3 s, so the first init waits 3.5 s from boot
TEST_F(LD2410SWriteTest, FirstInitWaitsForTheModule) {
  this->loop_at_(500);
  this->loop_at_(3499);
  EXPECT_TRUE(this->uart_.commands.empty());
  this->loop_at_(3500);
  EXPECT_EQ(this->uart_.commands, CONFIG_MODE_ON);
}

// A frame from the module shows it is up already (a restart of this device only), so init starts at once
TEST_F(LD2410SWriteTest, FirstInitStartsOnTheFirstFrame) {
  this->loop_at_(500);
  this->uart_.queue({0x6E, 0x00, 0x00, 0x00, 0x62});
  this->loop_at_(800);
  EXPECT_EQ(this->uart_.commands, CONFIG_MODE_ON);
}

// A command answered with the wake-up acknowledgement was lost, so it is sent again after the pause, and that
// does not count as a missed acknowledgement
TEST_F(LD2410SWriteTest, WakeUpAcknowledgementResendsTheCommand) {
  this->uart_.wake_on = 0x0000;
  this->run_init_(START_FAR_FROM_WRAP);
  std::vector<uint16_t> expected = INIT_COMMANDS;
  expected.insert(expected.begin() + 1, 0x0000);
  EXPECT_EQ(this->uart_.commands, expected);
  EXPECT_FALSE(this->radar_.status_has_warning());
}

// A value equal to the module's writes nothing, and changes in quick succession give one write
TEST_F(LD2410SWriteTest, OnlyChangedValuesAreWrittenOnce) {
  uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  ASSERT_EQ(this->uart_.commands, INIT_COMMANDS);
  this->sent_ = this->uart_.commands.size();
  EXPECT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_NO_DELAY, 10));  // the module's own value
  EXPECT_TRUE(this->write_from_(now + WRITE_DELAY_MS, 4).empty());
  now += WRITE_DELAY_MS + 4 * STEP_MS;
  for (uint8_t value : {20, 30, 40}) {
    this->write_from_(now, 1);
    EXPECT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_NO_DELAY, value));
    now += 500;
  }
  EXPECT_EQ(this->write_from_(now + WRITE_DELAY_MS, 8), WRITE_COMMANDS);
  EXPECT_EQ(this->uart_.frames[this->sent_ + 1][NO_DELAY_VALUE_POS], 40);
}

// A module that stops answering is an error after four failed inits in a row; the next finished init clears it
TEST_F(LD2410SWriteTest, ModuleThatDoesNotAnswerIsAnError) {
  this->uart_.silent = true;
  uint32_t now = START_FAR_FROM_WRAP;
  for (int pass = 0; pass < 200 && !this->radar_.status_has_error(); pass++, now += STEP_MS)
    this->loop_at_(now);
  EXPECT_TRUE(this->radar_.status_has_error());
  EXPECT_EQ(std::count(this->uart_.commands.begin(), this->uart_.commands.end(), 0x00FE), 4);
  this->uart_.silent = false;
  this->run_init_(now + 16000);
  EXPECT_FALSE(this->radar_.status_has_error());
  EXPECT_FALSE(this->radar_.status_has_warning());
}

// After a lost link only inits that get no answer count: the error comes after four of them, not three
TEST_F(LD2410SWriteTest, LostLinkIsNotAFailedInit) {
  uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  this->uart_.silent = true;
  for (int pass = 0; pass < 400 && !this->radar_.status_has_error(); pass++, now += STEP_MS)
    this->loop_at_(now);
  ASSERT_TRUE(this->radar_.status_has_error());
  const auto sent = this->write_from_(now, 0);
  EXPECT_EQ(std::count(sent.begin(), sent.end(), 0x00FE), 4);
}

// A command the module rejects in every init also ends in the error, as setup never finishes
TEST_F(LD2410SWriteTest, CommandRejectedInEveryInitIsAnError) {
  this->uart_.reject = 0x0071;
  uint32_t now = START_FAR_FROM_WRAP;
  for (int pass = 0; pass < 400 && !this->radar_.status_has_error(); pass++, now += STEP_MS)
    this->loop_at_(now);
  EXPECT_TRUE(this->radar_.status_has_error());
  EXPECT_EQ(std::count(this->uart_.commands.begin(), this->uart_.commands.end(), 0x00FE), 4);
}

// A module that answers a command only with wake-up acknowledgements uses up its retries, so the init starts over
TEST_F(LD2410SWriteTest, WakeUpResendsAreLimited) {
  this->uart_.wake_on = 0x0000;
  this->uart_.wake_always = true;
  uint32_t now = START_FAR_FROM_WRAP;
  for (int pass = 0; pass < 12; pass++, now += STEP_MS)
    this->loop_at_(now);
  EXPECT_EQ(this->uart_.commands, (std::vector<uint16_t>{0x00FF, 0x0000, 0x0000, 0x0000, 0x00FE}));
  EXPECT_TRUE(this->radar_.status_has_warning());
}

// A change made after the write went out is not undone by the read after it, and goes out in one more write
TEST_F(LD2410SWriteTest, ChangeDuringAWriteIsWrittenNext) {
  uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  ASSERT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_NO_DELAY, 30));
  now += WRITE_DELAY_MS;
  for (int pass = 0; pass < 10 && this->uart_.commands.back() != 0x0070; pass++)
    this->write_from_(now += STEP_MS, 1);
  ASSERT_EQ(this->uart_.commands.back(), 0x0070);
  ASSERT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_NO_DELAY, 40));  // the read still answers 10 s
  std::vector<uint16_t> two_writes = WRITE_COMMANDS;
  two_writes.insert(two_writes.end(), WRITE_COMMANDS.begin(), WRITE_COMMANDS.end());
  EXPECT_EQ(this->write_from_(now + STEP_MS, 20), two_writes);
  EXPECT_EQ(this->uart_.frames[this->sent_ + 1][NO_DELAY_VALUE_POS], 30);
  EXPECT_EQ(this->uart_.frames[this->sent_ + 5][NO_DELAY_VALUE_POS], 40);
}

// A read-back with a value out of range disables changes, so a change waiting for the next write is not written
TEST_F(LD2410SWriteTest, ChangeIsNotWrittenAfterAnOutOfRangeRead) {
  uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  ASSERT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_NO_DELAY, 30));
  now += WRITE_DELAY_MS;
  for (int pass = 0; pass < 10 && this->uart_.commands.back() != 0x0070; pass++)
    this->write_from_(now += STEP_MS, 1);
  ASSERT_EQ(this->uart_.commands.back(), 0x0070);
  ASSERT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_NO_DELAY, 40));
  this->uart_.out_of_range = true;
  const auto sent = this->write_from_(now + STEP_MS, 20);
  EXPECT_EQ(std::count(sent.begin(), sent.end(), 0x0070), 1);
}

#ifdef USE_NUMBER
class TestNumber : public number::Number {
 protected:
  void control(float value) override {}
};

// A refused change shows the stored value again instead of the one the module never got
TEST_F(LD2410SWriteTest, RefusedChangeShowsTheStoredValue) {
  TestNumber min_distance;
  this->radar_.set_number(Parameter::PARAMETER_MIN_DISTANCE, &min_distance);
  this->run_init_(START_FAR_FROM_WRAP);  // the module has gates 1 to 8
  int published = 0;
  min_distance.add_on_state_callback([&published](float) { published++; });
  this->radar_.control_number(&min_distance, 11.2f);
  EXPECT_EQ(published, 1);  // so Home Assistant drops the value it showed
  EXPECT_FLOAT_EQ(min_distance.state, 0.7f);
}

// Firmware other than 1.1.1 found by a later init reads no parameters, so the earlier module's values are cleared
TEST_F(LD2410SWriteTest, OtherFirmwareLaterClearsTheShownValues) {
  TestNumber no_delay;
  this->radar_.set_number(Parameter::PARAMETER_NO_DELAY, &no_delay);
  uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  ASSERT_FLOAT_EQ(no_delay.state, 10.0f);
  this->uart_.firmware[1] = 2;  // a module on firmware 1.2.1 took its place
  this->loop_at_(now += 5100);  // no frame for longer than the link timeout, so init starts over
  this->run_init_(now + STEP_MS);
  EXPECT_TRUE(std::isnan(no_delay.state));
}
#endif

// Firmware other than exactly 1.1.1, older or newer, only passes on the reports: after the version read nothing is
// sent but the end of configuration mode, not even the output mode, and no setting is written
TEST_F(LD2410SWriteTest, OtherFirmwareOnlyPassesReports) {
  for (auto firmware : {std::array<uint8_t, 3>{1, 0, 1}, std::array<uint8_t, 3>{1, 2, 1},
                        std::array<uint8_t, 3>{2, 1, 1}, std::array<uint8_t, 3>{1, 1, 2}}) {
    LD2410SComponent radar;
    FakeUART uart;
    radar.set_uart_parent(&uart);
    std::copy(firmware.begin(), firmware.end(), uart.firmware);
    uint32_t now = START_FAR_FROM_WRAP;
    for (int pass = 0; pass < 20; pass++, now += STEP_MS) {
      LoopBlockingGuard guard{nullptr, nullptr, now};
      radar.loop();
    }
    EXPECT_EQ(uart.commands, (std::vector<uint16_t>{0x00FF, 0x0000, 0x00FE}));
    EXPECT_FALSE(radar.status_has_warning());
    EXPECT_FALSE(radar.set_parameter(Parameter::PARAMETER_NO_DELAY, 30));
  }
}

class LD2410SPresenceTest : public LD2410SWriteTest {
 protected:
  // Runs init with presence on, changes a setting and returns once its write session has started
  void start_write_session_() {
    this->radar_.set_has_target_binary_sensor(&this->presence_);
    this->now_ = this->run_init_(START_FAR_FROM_WRAP);
    this->frame_(2);
    ASSERT_TRUE(this->presence_.state);
    ASSERT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_NO_DELAY, 30));
    this->sent_ = this->uart_.commands.size();
    for (int pass = 0; pass < 10 && this->uart_.commands.size() == this->sent_; pass++)
      this->frame_(2);
    ASSERT_EQ(this->uart_.commands.size(), this->sent_ + 1);  // configuration mode on was sent
  }
  void frame_(uint8_t state) {
    this->uart_.queue({0x6E, state, 0x64, 0x00, 0x62});
    this->loop_at_(this->now_ += STEP_MS);
  }

  binary_sensor::BinarySensor presence_;
  uint32_t now_{0};
};

// The module reports no presence after the session until it confirms it again; that is not published
TEST_F(LD2410SPresenceTest, KeptUntilTheModuleConfirmsIt) {
  this->start_write_session_();
  for (int pass = 0; pass < 8; pass++)
    this->frame_(0);
  EXPECT_EQ(std::vector<uint16_t>(this->uart_.commands.begin() + this->sent_, this->uart_.commands.end()),
            WRITE_COMMANDS);
  EXPECT_TRUE(this->presence_.state);
  this->frame_(2);
  this->frame_(0);  // confirmed once, so the next no-presence frame counts
  EXPECT_FALSE(this->presence_.state);
}

// A frame the module sent before it entered configuration mode still shows presence; it confirms nothing
TEST_F(LD2410SPresenceTest, NotConfirmedDuringTheSession) {
  this->start_write_session_();
  this->frame_(2);
  for (int pass = 0; pass < 8; pass++)
    this->frame_(0);
  EXPECT_TRUE(this->presence_.state);
}

// A rejected write reads the values back in a new init, which also restarts the module's detection: presence stays
TEST_F(LD2410SPresenceTest, KeptThroughARejectedWrite) {
  this->uart_.reject = 0x0070;
  this->start_write_session_();
  for (int pass = 0; pass < 16; pass++)
    this->frame_(0);
  EXPECT_EQ(std::count(this->uart_.commands.begin(), this->uart_.commands.end(), 0x0071), 2);  // init, read-back
  EXPECT_TRUE(this->presence_.state);
}

// A second write while the first one's hold runs restarts the detection again, so the hold starts over
TEST_F(LD2410SPresenceTest, KeptThroughASecondWrite) {
  this->start_write_session_();
  for (int pass = 0; pass < 8; pass++)
    this->frame_(0);
  ASSERT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_NO_DELAY, 40));
  const uint32_t second = this->now_;
  while (this->now_ - second < 11000)  // past the first hold, inside the second one
    this->frame_(0);
  EXPECT_EQ(std::count(this->uart_.commands.begin(), this->uart_.commands.end(), 0x0070), 2);
  EXPECT_TRUE(this->presence_.state);
}

// Without a confirmation the module's own state is published again 10 s after the session started
TEST_F(LD2410SPresenceTest, KeptAtMostTenSeconds) {
  this->start_write_session_();
  const uint32_t started = this->now_;
  while (this->now_ - started < 9900)
    this->frame_(0);
  EXPECT_TRUE(this->presence_.state);
  this->frame_(0);
  this->frame_(0);
  EXPECT_FALSE(this->presence_.state);
}

// When the module goes quiet after a held no-presence report, the hold still ends after 10 s
TEST_F(LD2410SPresenceTest, ReleasedWithoutAnotherFrame) {
  this->start_write_session_();
  const uint32_t started = this->now_;
  for (int pass = 0; pass < 8; pass++)
    this->frame_(0);
  EXPECT_TRUE(this->presence_.state);
  while (this->now_ - started < 10500)
    this->loop_at_(this->now_ += STEP_MS);
  EXPECT_FALSE(this->presence_.state);
}

// After a rejected write the values are read back by a new init, whose first command keeps the pause the module
// takes after every acknowledgement
TEST_F(LD2410SWriteTest, RejectedWriteKeepsThePause) {
  uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->uart_.reject = 0x0070;
  ASSERT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_NO_DELAY, 30));
  now += WRITE_DELAY_MS;
  for (int pass = 0; pass < 10 && this->uart_.commands.back() != 0x0070; pass++)
    this->write_from_(now += STEP_MS, 1);
  ASSERT_EQ(this->uart_.commands.back(), 0x0070);
  this->sent_ = this->uart_.commands.size();
  this->loop_at_(now + 10);  // takes the rejecting acknowledgement
  this->loop_at_(now + 309);
  EXPECT_EQ(this->uart_.commands.size(), this->sent_);
  this->loop_at_(now + 310);
  EXPECT_EQ(std::vector<uint16_t>(this->uart_.commands.begin() + this->sent_, this->uart_.commands.end()),
            CONFIG_MODE_ON);
}

#ifdef USE_LD2410S_FACTORY_RESET
static const std::vector<uint16_t> FACTORY_RESET_COMMANDS = {0x00FF, 0x0070, 0x0072, 0x0074, 0x0076, 0x0078, 0x0071,
#ifdef USE_LD2410S_THRESHOLDS
                                                             0x0073, 0x0075, 0x0077, 0x0079,
#endif
                                                             0x00FE};
// Command frames: 8 bytes before the first key, then a 2-byte key and a 4-byte value per entry
static constexpr size_t entry_pos(size_t entry) { return 8 + entry * 6; }

// Every stored parameter and all four threshold tables go out in one session, nearest gate first, and are read back
TEST_F(LD2410SWriteTest, FactoryResetWritesEverythingInOneSession) {
  const uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  this->radar_.factory_reset();
  ASSERT_EQ(this->write_from_(now + STEP_MS, 30), FACTORY_RESET_COMMANDS);
  const auto &parameters = this->uart_.frames[this->sent_ + 1];
  ASSERT_EQ(parameters.size(), 12u + 13 * 6);
  EXPECT_EQ(parameters[entry_pos(0)], 0x0A);  // nearest gate
  EXPECT_EQ(parameters[entry_pos(0) + 2], 0);
  EXPECT_EQ(parameters[entry_pos(1)], 0x05);  // farthest gate
  EXPECT_EQ(parameters[entry_pos(1) + 2], 12);
  EXPECT_EQ(parameters[entry_pos(12)], 0x0D);  // calibration scan time
  EXPECT_EQ(parameters[entry_pos(12) + 2], 120);
  const auto &trigger = this->uart_.frames[this->sent_ + 2];
  ASSERT_EQ(trigger.size(), 108u);  // the longest frame the module takes
  EXPECT_EQ(trigger[entry_pos(0) + 2], 48);
  EXPECT_EQ(trigger[entry_pos(15)], 15);  // gate number as the key
  EXPECT_EQ(trigger[entry_pos(15) + 2], 31);
  EXPECT_EQ(this->uart_.frames[this->sent_ + 5][entry_pos(1) + 2], 38);  // still, gate 1
}

// A wake-up acknowledgement in the middle means the module left configuration mode: the reset starts again
TEST_F(LD2410SWriteTest, InterruptedFactoryResetStartsAgain) {
  const uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  this->uart_.wake_on = 0x0074;
  this->radar_.factory_reset();
  std::vector<uint16_t> expected = {0x00FF, 0x0070, 0x0072, 0x0074};
  expected.insert(expected.end(), FACTORY_RESET_COMMANDS.begin(), FACTORY_RESET_COMMANDS.end());
  EXPECT_EQ(this->write_from_(now + STEP_MS, 50), expected);
}

// A rejected write reads the module back in a new init and then runs the reset again, three times at most; the
// module's values are shown and can be changed afterwards
TEST_F(LD2410SWriteTest, RejectedFactoryResetIsTriedThreeTimes) {
#ifdef USE_NUMBER
  TestNumber min_distance;
  this->radar_.set_number(Parameter::PARAMETER_MIN_DISTANCE, &min_distance);
#endif
  const uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  this->uart_.reject = 0x0076;
  this->radar_.factory_reset();
  const auto sent = this->write_from_(now + STEP_MS, 120);
  EXPECT_EQ(std::count(sent.begin(), sent.end(), 0x0070), 3);
  EXPECT_EQ(std::count(sent.begin(), sent.end(), 0x0076), 3);
  EXPECT_EQ(std::count(sent.begin(), sent.end(), 0x0000), 3);  // one init after each attempt, no extra one
  EXPECT_EQ(sent.back(), 0x00FE);                              // the init after the last attempt ended
#ifdef USE_NUMBER
  EXPECT_FLOAT_EQ(min_distance.state, 0.7f);  // the module's gate 1, not the factory gate 0
#endif
  EXPECT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_NO_DELAY, 30));
}

// After the third interruption the reset is given up: the rest of it is not written in the session the wake-up opened
TEST_F(LD2410SWriteTest, InterruptedFactoryResetIsGivenUp) {
  const uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  this->uart_.wake_on = 0x0074;
  this->uart_.wake_always = true;
  this->radar_.factory_reset();
  const auto sent = this->write_from_(now + STEP_MS, 90);
  EXPECT_EQ(std::count(sent.begin(), sent.end(), 0x0074), 3);
  EXPECT_EQ(std::count(sent.begin(), sent.end(), 0x0076), 0);
  EXPECT_EQ(sent.back(), 0x00FE);  // the init that reads the module back
}

TEST_F(LD2410SWriteTest, FactoryResetNeedsFirmware111) {
  this->uart_.firmware[2] = 0;  // 1.1.0
  const uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  this->radar_.factory_reset();
  EXPECT_TRUE(this->write_from_(now + STEP_MS, 6).empty());
}
#endif

#ifdef USE_LD2410S_FACTORY_RESET
// A reset interrupted by a wake-up starts again after the pause; presence stays held meanwhile
TEST_F(LD2410SPresenceTest, KeptThroughAnInterruptedFactoryReset) {
  this->radar_.set_has_target_binary_sensor(&this->presence_);
  this->now_ = this->run_init_(START_FAR_FROM_WRAP);
  this->frame_(2);
  ASSERT_TRUE(this->presence_.state);
  this->uart_.wake_on = 0x0074;
  this->radar_.factory_reset();
  const size_t sent = this->uart_.commands.size();
  for (int pass = 0; pass < 10 && this->uart_.commands.size() == sent; pass++)
    this->frame_(2);
  // The module stops reporting presence while the reset runs, is interrupted and starts again
  for (int pass = 0; pass < 16; pass++)
    this->frame_(0);
  EXPECT_GE(std::count(this->uart_.commands.begin() + sent, this->uart_.commands.end(), 0x0070), 2);
  EXPECT_TRUE(this->presence_.state);
}
#endif

#ifdef USE_LD2410S_FACTORY_RESET
// The module sends no reports during a session; the 5 s link check counts from the session's end, so a long reset
// does not count as a lost link
TEST_F(LD2410SWriteTest, LinkCheckWaitsForTheSessionEnd) {
  uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  this->radar_.factory_reset();
  for (int pass = 0; pass < 40 && this->uart_.commands.size() < this->sent_ + FACTORY_RESET_COMMANDS.size(); pass++)
    this->loop_at_(now += STEP_MS);
  ASSERT_EQ(std::vector<uint16_t>(this->uart_.commands.begin() + this->sent_, this->uart_.commands.end()),
            FACTORY_RESET_COMMANDS);
  this->loop_at_(now += STEP_MS);  // takes its acknowledgement
  const uint32_t ended = now;
  while (now - ended < 4500)
    this->loop_at_(now += STEP_MS);
  // No new init, which would read the version again
  EXPECT_EQ(std::count(this->uart_.commands.begin() + this->sent_, this->uart_.commands.end(), 0x0000), 0);
}
#endif

#ifdef USE_LD2410S_FACTORY_RESET
// A reset pressed during an ordinary write is not undone by that write's read-back, and a change made after the press
// is written after the reset
TEST_F(LD2410SWriteTest, ChangeAfterAFactoryResetPressIsKept) {
  uint32_t now = this->run_init_(START_FAR_FROM_WRAP);  // the module has gates 1 to 8
  this->sent_ = this->uart_.commands.size();
  ASSERT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_NO_DELAY, 30));
  now += WRITE_DELAY_MS;
  for (int pass = 0; pass < 10 && this->uart_.commands.back() != 0x00FF; pass++)
    this->write_from_(now += STEP_MS, 1);
  ASSERT_EQ(this->uart_.commands.back(), 0x00FF);  // the ordinary write session started
  this->radar_.factory_reset();
  ASSERT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_MAX_DISTANCE, 10));
  this->write_from_(now + STEP_MS, 60);
  // The last parameter write comes after the reset: factory values with the change
  const std::vector<uint8_t> *last = nullptr;
  for (const auto &frame : this->uart_.frames) {
    if (frame[6] == 0x70)
      last = &frame;
  }
  ASSERT_NE(last, nullptr);
  ASSERT_EQ(last->size(), WRITE_FRAME_SIZE);
  EXPECT_EQ((*last)[MAX_DISTANCE_VALUE_POS], 10);
  EXPECT_EQ((*last)[NO_DELAY_VALUE_POS], 40);
}
#endif

#ifdef USE_LD2410S_CALIBRATION_START
static const std::vector<uint16_t> CALIBRATION_COMMANDS = {0x00FF, 0x0009, 0x00FE};

class LD2410SCalibrationTest : public LD2410SWriteTest {
 protected:
  // Runs init and a calibration session; returns once the end of configuration mode, which starts the scan, is taken
  void start_scan_(uint8_t trigger_factor = 2, uint8_t hold_factor = 1) {
    this->now_ = this->run_init_(START_FAR_FROM_WRAP);
    this->sent_ = this->uart_.commands.size();
    this->radar_.start_calibration(trigger_factor, hold_factor);
    for (int pass = 0; pass < 10 && this->sent_since_().size() < CALIBRATION_COMMANDS.size(); pass++)
      this->write_from_(this->now_ += STEP_MS, 1);
    this->loop_at_(this->now_ += STEP_MS);  // takes the acknowledgement that starts the scan
    ASSERT_EQ(this->sent_since_(), CALIBRATION_COMMANDS);
    this->sent_ = this->uart_.commands.size();
  }
  void progress_(uint8_t percent) {
    this->uart_.queue({0xF4, 0xF3, 0xF2, 0xF1, 0x03, 0x00, 0x03, percent, 0x00, 0xF8, 0xF7, 0xF6, 0xF5});
    this->loop_at_(this->now_ += 260);
  }
  // Loops without data until the given time, the way the module is silent while it restarts
  void quiet_until_(uint32_t until) {
    while (static_cast<int32_t>(until - this->now_) > 0)
      this->loop_at_(this->now_ += 100);
  }
  std::vector<uint16_t> sent_since_() const {
    return {this->uart_.commands.begin() + this->sent_, this->uart_.commands.end()};
  }

  uint32_t now_{0};
};

// The calibration command carries the two factors and the scan time; nothing is sent during the scan and for 5 s
// after the 100 % report, and then the whole init runs, because the module restarted
TEST_F(LD2410SCalibrationTest, WaitsForTheScanThenRunsTheInit) {
  this->start_scan_(3, 0);
  const auto &frame = this->uart_.frames[this->sent_ - 2];
  EXPECT_EQ(std::vector<uint8_t>(frame.begin() + 8, frame.begin() + 14), (std::vector<uint8_t>{3, 0, 0, 0, 120, 0}));
  for (uint8_t percent = 0; percent <= 100; percent += 20)
    this->progress_(percent);
  const uint32_t done = this->now_;
  this->quiet_until_(done + 4900);
  EXPECT_TRUE(this->sent_since_().empty());
  this->run_init_(done + 5100);
  EXPECT_EQ(this->sent_since_(), INIT_COMMANDS);
}

// A second press, a settings change and a state lock during the scan start nothing
TEST_F(LD2410SCalibrationTest, ChangesDuringTheScanAreRefused) {
  this->start_scan_();
  this->progress_(30);
  this->radar_.start_calibration(2, 1);
  EXPECT_FALSE(this->radar_.set_parameter(Parameter::PARAMETER_NO_DELAY, 30));
#ifdef USE_LD2410S_STATE_LOCK
  this->radar_.lock_state(2);
#endif
  this->progress_(60);
  EXPECT_TRUE(this->sent_since_().empty());
  this->progress_(100);
  const uint32_t done = this->now_;
  this->quiet_until_(done + 5000);
  uint32_t now = this->run_init_(done + 5100);
  this->write_from_(now + STEP_MS, 6);  // nothing was left pending for after the scan
  EXPECT_EQ(this->sent_since_(), INIT_COMMANDS);
}

// After a restart of this device in the middle of a scan the first frames are progress reports: the init waits until
// the scan is over
TEST_F(LD2410SCalibrationTest, ScanSeenAtBootHoldsTheInit) {
  this->now_ = 500;
  for (uint8_t percent = 40; percent <= 100; percent += 20)
    this->progress_(percent);
  const uint32_t done = this->now_;
  this->quiet_until_(done + 4900);
  EXPECT_TRUE(this->uart_.commands.empty());
  this->run_init_(done + 5100);
  EXPECT_EQ(this->uart_.commands, INIT_COMMANDS);
}

// An init that already started before the first progress report holds its next command until the scan is over
TEST_F(LD2410SCalibrationTest, ScanSeenDuringTheInitHoldsIt) {
  this->now_ = START_FAR_FROM_WRAP;
  this->loop_at_(this->now_);
  ASSERT_EQ(this->uart_.commands, CONFIG_MODE_ON);
  for (uint8_t percent = 40; percent <= 100; percent += 20)
    this->progress_(percent);
  const uint32_t done = this->now_;
  this->quiet_until_(done + 4900);
  EXPECT_EQ(this->uart_.commands, CONFIG_MODE_ON);
  this->sent_ = 1;
  this->run_init_(done + 5100);
  EXPECT_EQ(this->sent_since_(), INIT_COMMANDS);
}

// A restart of this device right at the 100 % report still waits the settle time before the init
TEST_F(LD2410SCalibrationTest, FullReportAtBootHoldsTheInit) {
  this->now_ = START_FAR_FROM_WRAP;
  this->progress_(100);
  const uint32_t done = this->now_;
  this->quiet_until_(done + 4900);
  EXPECT_TRUE(this->uart_.commands.empty());
  this->run_init_(done + 5100);
  EXPECT_EQ(this->uart_.commands, INIT_COMMANDS);
}

// A lost acknowledgement of the end of configuration mode is not answered by sending it again into the scan
TEST_F(LD2410SCalibrationTest, LostScanStartAcknowledgementIsNotResent) {
  this->now_ = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  this->radar_.start_calibration(2, 1);
  for (int pass = 0; pass < 10 && this->uart_.commands.back() != 0x0009; pass++)
    this->write_from_(this->now_ += STEP_MS, 1);
  ASSERT_EQ(this->uart_.commands.back(), 0x0009);
  this->loop_at_(this->now_ += STEP_MS);  // takes its acknowledgement
  this->uart_.silent = true;
  this->loop_at_(this->now_ += STEP_MS);  // sends the end of configuration mode
  this->quiet_until_(this->now_ + 700);   // the first report comes late
  this->progress_(0);
  this->progress_(10);
  this->quiet_until_(this->now_ + 2000);
  EXPECT_EQ(this->sent_since_(), CALIBRATION_COMMANDS);
}

// A new scan (from the vendor's tool) right after the end of the last one holds the init too
TEST_F(LD2410SCalibrationTest, NewScanAfterTheEndHoldsTheInit) {
  this->start_scan_();
  this->progress_(100);
  this->quiet_until_(this->now_ + 3000);
  this->progress_(10);
  this->progress_(60);
  const uint32_t last = this->now_;
  this->quiet_until_(last + 9000);
  EXPECT_TRUE(this->sent_since_().empty());
  this->progress_(100);
  const uint32_t done = this->now_;
  this->quiet_until_(done + 4900);
  EXPECT_TRUE(this->sent_since_().empty());
  this->run_init_(done + 5100);
  EXPECT_EQ(this->sent_since_(), INIT_COMMANDS);
}

// Progress above 100 % is line noise: it does not count as a scan
TEST_F(LD2410SCalibrationTest, ProgressAboveFullIsNoise) {
  this->now_ = this->run_init_(START_FAR_FROM_WRAP);
  this->uart_.queue({0xF4, 0xF3, 0xF2, 0xF1, 0x03, 0x00, 0x03, 0xFF, 0xFF, 0xF8, 0xF7, 0xF6, 0xF5});
  this->loop_at_(this->now_ += STEP_MS);
  EXPECT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_NO_DELAY, 30));
}

// A change waiting for its write goes out before the calibration session
TEST_F(LD2410SCalibrationTest, PendingWriteGoesBeforeTheScan) {
  this->now_ = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  ASSERT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_NO_DELAY, 30));
  this->radar_.start_calibration(2, 1);
  std::vector<uint16_t> expected = WRITE_COMMANDS;
  expected.insert(expected.end(), CALIBRATION_COMMANDS.begin(), CALIBRATION_COMMANDS.end());
  EXPECT_EQ(this->write_from_(this->now_ + STEP_MS, 18), expected);
}

// Changes are refused from the start of the calibration session, before the scan is reported
TEST_F(LD2410SCalibrationTest, ChangesRefusedDuringTheSession) {
  this->now_ = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  this->radar_.start_calibration(2, 1);
  this->write_from_(this->now_ += STEP_MS, 1);
  ASSERT_EQ(this->sent_since_(), CONFIG_MODE_ON);
  EXPECT_FALSE(this->radar_.set_parameter(Parameter::PARAMETER_NO_DELAY, 30));
}

#ifdef USE_BINARY_SENSOR
// calibration_running shows off after the setup, and progress 100 % after a lost last report
TEST_F(LD2410SCalibrationTest, EntitiesShowTheEnd) {
  binary_sensor::BinarySensor running;
  sensor::Sensor progress;
  this->radar_.set_calibration_running_binary_sensor(&running);
  this->radar_.set_calibration_progress_sensor(&progress);
  this->start_scan_();
  EXPECT_TRUE(running.has_state());
  this->progress_(80);
  EXPECT_TRUE(running.state);
  this->quiet_until_(this->now_ + 3000);
  this->uart_.queue({0x6E, 0x00, 0x00, 0x00, 0x62});
  this->loop_at_(this->now_ += 100);
  EXPECT_FLOAT_EQ(progress.state, 100.0f);
  EXPECT_FALSE(running.state);
}
#endif

// When the 100 % report is lost, the first presence report after the module's restart ends the scan
TEST_F(LD2410SCalibrationTest, LostLastReportEndsTheScan) {
  this->start_scan_();
  this->progress_(80);
  this->quiet_until_(this->now_ + 3000);
  this->uart_.queue({0x6E, 0x00, 0x00, 0x00, 0x62});
  this->loop_at_(this->now_ += 100);
  const uint32_t restarted = this->now_;
  this->quiet_until_(restarted + 4900);
  EXPECT_TRUE(this->sent_since_().empty());
  this->run_init_(restarted + 5100);
  EXPECT_EQ(this->sent_since_(), INIT_COMMANDS);
}

// A frame the module sent before the scan started does not end it
TEST_F(LD2410SCalibrationTest, EarlyPresenceReportDoesNotEndTheScan) {
  this->start_scan_();
  this->uart_.queue({0x6E, 0x02, 0x64, 0x00, 0x62});
  this->loop_at_(this->now_ += 100);
  this->progress_(10);
  this->quiet_until_(this->now_ + 6000);
  EXPECT_TRUE(this->sent_since_().empty());
}

// Presence held at the start of the scan stays through it, also after a no-target frame sent before the scan, and
// for up to 10 s after its end
TEST_F(LD2410SCalibrationTest, PresenceIsKeptThroughTheScan) {
  binary_sensor::BinarySensor presence;
  this->radar_.set_has_target_binary_sensor(&presence);
  this->now_ = this->run_init_(START_FAR_FROM_WRAP);
  this->uart_.queue({0x6E, 0x02, 0x64, 0x00, 0x62});
  this->loop_at_(this->now_ += STEP_MS);
  ASSERT_TRUE(presence.state);
  this->sent_ = this->uart_.commands.size();
  this->radar_.start_calibration(2, 1);
  for (int pass = 0; pass < 10 && this->sent_since_().size() < CALIBRATION_COMMANDS.size(); pass++)
    this->write_from_(this->now_ += STEP_MS, 1);
  this->uart_.queue({0x6E, 0x00, 0x00, 0x00, 0x62});  // sent before the module took the end of configuration mode
  this->loop_at_(this->now_ += STEP_MS);
  for (uint8_t percent = 0; percent < 100; percent += 2)  // about 13 s of progress reports
    this->progress_(percent);
  EXPECT_TRUE(presence.state);
  this->progress_(100);
  this->quiet_until_(this->now_ + 9000);  // the settle time and part of the hold after it
  EXPECT_TRUE(presence.state);
}

// Progress reports that stop without 100 % end the scan after 10 s
TEST_F(LD2410SCalibrationTest, SilenceEndsTheScan) {
  this->start_scan_();
  this->progress_(50);
  const uint32_t last = this->now_;
  this->quiet_until_(last + 9900);
  EXPECT_TRUE(this->sent_since_().empty());
  this->run_init_(last + 10100);
  EXPECT_EQ(this->sent_since_(), INIT_COMMANDS);
}
#endif

#ifdef USE_LD2410S_STANDARD_OUTPUT
// A standard frame: the state, distance 100 cm, the target's gate as a distance in cm, and the raw energy of gate 0
// and of every other gate
static std::vector<uint8_t> standard_frame(uint32_t gate0, uint32_t others, uint8_t state = 2, uint16_t target_cm = 0) {
  std::vector<uint8_t> frame = {0xF4, 0xF3, 0xF2, 0xF1, 0x46, 0x00, 0x01, state, 0x64, 0x00};
  frame.insert(frame.end(), {static_cast<uint8_t>(target_cm), static_cast<uint8_t>(target_cm >> 8)});
  for (uint8_t gate = 0; gate < 16; gate++) {
    const uint32_t value = gate == 0 ? gate0 : others;
    frame.insert(frame.end(), {static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8),
                               static_cast<uint8_t>(value >> 16), static_cast<uint8_t>(value >> 24)});
  }
  frame.insert(frame.end(), {0xF8, 0xF7, 0xF6, 0xF5});
  return frame;
}

// The init picks minimal output; a change of the mode is sent in a session of its own, with the mode's number
TEST_F(LD2410SWriteTest, OutputModeIsSent) {
  uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  ASSERT_EQ(this->uart_.commands, INIT_COMMANDS);
  EXPECT_EQ(this->uart_.frames[INIT_COMMANDS.size() - 2][10], 0);
  for (const auto mode : {OutputMode::OUTPUT_MODE_STANDARD, OutputMode::OUTPUT_MODE_ENGINEERING}) {
    this->sent_ = this->uart_.commands.size();
    this->radar_.set_output_mode(mode);
    ASSERT_EQ(this->write_from_(now += STEP_MS, 6), (std::vector<uint16_t>{0x00FF, 0x007A, 0x00FE}));
    now += 6 * STEP_MS;
    EXPECT_EQ(this->uart_.frames[this->sent_ + 1][10], static_cast<uint8_t>(mode));
  }
}

// A change after the init sent its mode, while the init still runs, gets a session of its own afterwards
TEST_F(LD2410SWriteTest, OutputModeChangedDuringInitIsSent) {
  uint32_t now = START_FAR_FROM_WRAP;
  for (int pass = 0; pass < 20 && (this->uart_.commands.empty() || this->uart_.commands.back() != 0x007A);
       pass++, now += STEP_MS)
    this->loop_at_(now);
  ASSERT_EQ(this->uart_.commands.back(), 0x007A);
  this->radar_.set_output_mode(OutputMode::OUTPUT_MODE_ENGINEERING);
  now = this->run_init_(now);
  ASSERT_EQ(this->uart_.commands, INIT_COMMANDS);
  this->sent_ = this->uart_.commands.size();
  ASSERT_EQ(this->write_from_(now + STEP_MS, 6), (std::vector<uint16_t>{0x00FF, 0x007A, 0x00FE}));
  EXPECT_EQ(this->uart_.frames[this->sent_ + 1][10], 2);
}

// Other firmware gets no output mode: neither from the select nor again when it keeps sending minimal frames
TEST_F(LD2410SWriteTest, OtherFirmwareGetsNoOutputMode) {
  this->uart_.firmware[1] = 0;
  this->radar_.set_output_mode(OutputMode::OUTPUT_MODE_STANDARD);
  uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  ASSERT_EQ(this->uart_.commands, (std::vector<uint16_t>{0x00FF, 0x0000, 0x00FE}));
  this->sent_ = this->uart_.commands.size();
  this->radar_.set_output_mode(OutputMode::OUTPUT_MODE_MINIMAL);
  this->radar_.set_output_mode(OutputMode::OUTPUT_MODE_ENGINEERING);
  EXPECT_TRUE(this->write_from_(now + STEP_MS, 20).empty());
}

#ifdef USE_SENSOR
// Every new frame shows its energy in whole dB on the threshold scale; a repeated frame and 0 dB are no reading, and
// three new frames in a row with a raw 0 show the gate as unknown
TEST_F(LD2410SWriteTest, StandardFramesPublishEnergyPerFrame) {
  sensor::Sensor gate0, gate3;
  this->radar_.set_energy_sensor(0, &gate0);
  this->radar_.set_energy_sensor(3, &gate3);
  int published = 0;
  gate3.add_on_state_callback([&published](float) { published++; });
  uint32_t at = this->run_init_(START_FAR_FROM_WRAP);
  auto frame = [&](uint32_t energy0, uint32_t energy) {
    this->uart_.queue(standard_frame(energy0, energy, 2, 70));
    this->loop_at_(at += STEP_MS);
  };
  frame(10000, 10000);
  EXPECT_FALSE(gate3.has_state());  // still minimal output
  this->radar_.set_output_mode(OutputMode::OUTPUT_MODE_STANDARD);
  frame(10000, 10000);  // 40 dB
  EXPECT_FLOAT_EQ(gate3.state, 40.0f);
  frame(10000, 10000);  // the module repeating the frame
  EXPECT_EQ(published, 1);
  frame(100000, 50);  // below 0 dB on gate 3: not shown
  EXPECT_FLOAT_EQ(gate0.state, 60.0f);
  EXPECT_FLOAT_EQ(gate3.state, 40.0f);
  frame(1, 0);  // one raw 0, as after every state change
  frame(2, 0);
  EXPECT_FLOAT_EQ(gate3.state, 40.0f);
  frame(3, 0);  // the third in a row
  EXPECT_TRUE(std::isnan(gate3.state));
  frame(4, 0);
  EXPECT_EQ(published, 2);  // unknown only once
  frame(5, 1000);           // 20 dB
  EXPECT_FLOAT_EQ(gate3.state, 20.0f);
  this->radar_.set_output_mode(OutputMode::OUTPUT_MODE_MINIMAL);
  EXPECT_TRUE(std::isnan(gate3.state));
}

// Outside state 2 every frame is a measurement: identical frames with a gate at 0 still show it as unknown
TEST_F(LD2410SWriteTest, RepeatedZeroEnergyOutsideStateTwoBecomesUnknown) {
  sensor::Sensor gate3;
  this->radar_.set_energy_sensor(3, &gate3);
  uint32_t at = this->run_init_(START_FAR_FROM_WRAP);
  this->radar_.set_output_mode(OutputMode::OUTPUT_MODE_STANDARD);
  auto frame = [&](uint32_t energy, uint8_t state) {
    this->uart_.queue(standard_frame(energy, energy, state, 0));
    this->loop_at_(at += STEP_MS);
  };
  frame(10000, 2);  // 40 dB
  EXPECT_FLOAT_EQ(gate3.state, 40.0f);
  frame(0, 0);
  frame(0, 0);
  EXPECT_FLOAT_EQ(gate3.state, 40.0f);
  frame(0, 0);  // the third identical frame in a row
  EXPECT_TRUE(std::isnan(gate3.state));
}

// The state comes from every frame; the target gate only from standard frames, where 0 means gate 0 only when the
// state has a target
TEST_F(LD2410SWriteTest, DetectionStateAndTargetGate) {
  sensor::Sensor state, gate;
  text_sensor::TextSensor state_text;
  this->radar_.set_detection_state_sensor(&state);
  this->radar_.set_target_gate_sensor(&gate);
  this->radar_.set_detection_state_text_sensor(&state_text);
  uint32_t at = this->run_init_(START_FAR_FROM_WRAP);
  auto queue = [&](const std::vector<uint8_t> &bytes) {
    this->uart_.queue(bytes);
    this->loop_at_(at += STEP_MS);
  };
  queue({0x6E, 0x01, 0x00, 0x00, 0x62});
  EXPECT_FLOAT_EQ(state.state, 1.0f);
  EXPECT_EQ(state_text.get_state(), "Presence check");
  EXPECT_FALSE(gate.has_state());
  this->radar_.set_output_mode(OutputMode::OUTPUT_MODE_STANDARD);
  queue(standard_frame(100, 100, 2, 140));
  EXPECT_EQ(state_text.get_state(), "Presence");
  EXPECT_FLOAT_EQ(gate.state, 2.0f);
  queue(standard_frame(100, 100, 3, 0));
  EXPECT_FLOAT_EQ(state.state, 3.0f);
  EXPECT_FLOAT_EQ(gate.state, 0.0f);
  queue(standard_frame(100, 100, 0, 0));
  EXPECT_EQ(state_text.get_state(), "Clear");
  EXPECT_TRUE(std::isnan(gate.state));
  queue(standard_frame(100, 100, 2, 1200));  // gate 17 does not exist: line noise, ignored
  EXPECT_TRUE(std::isnan(gate.state));
  this->radar_.set_output_mode(OutputMode::OUTPUT_MODE_MINIMAL);
  EXPECT_TRUE(std::isnan(gate.state));
}

// A state locked from the vendor's tool comes with 0x10 added and is taken as that state; other states stay noise
TEST_F(LD2410SWriteTest, LockedStateIsTaken) {
  sensor::Sensor state;
  binary_sensor::BinarySensor presence;
  this->radar_.set_detection_state_sensor(&state);
  this->radar_.set_has_target_binary_sensor(&presence);
  uint32_t at = this->run_init_(START_FAR_FROM_WRAP);
  this->uart_.queue({0x6E, 0x12, 0x64, 0x00, 0x62});
  this->loop_at_(at += STEP_MS);
  EXPECT_FLOAT_EQ(state.state, 2.0f);
  EXPECT_TRUE(presence.state);
  this->uart_.queue({0x6E, 0x14, 0x64, 0x00, 0x62});
  this->loop_at_(at + STEP_MS);
  EXPECT_FLOAT_EQ(state.state, 2.0f);
}
#endif

// With standard output on, minimal frames long after the module took the mode mean it restarted: the init runs again
// and sends the mode; minimal frames already on the way right after the switch do not
TEST_F(LD2410SWriteTest, MinimalFramesAfterAModuleRestartRunTheInit) {
  uint32_t at = this->run_init_(START_FAR_FROM_WRAP) + 3000;
  this->sent_ = this->uart_.commands.size();
  this->radar_.set_output_mode(OutputMode::OUTPUT_MODE_STANDARD);
  // A minimal frame before the switch's session: the switch is sent, the init is not run
  this->uart_.queue({0x6E, 0x02, 0x64, 0x00, 0x62});
  for (int pass = 0; pass < 6; pass++)
    this->loop_at_(at += STEP_MS);
  ASSERT_EQ(std::vector<uint16_t>(this->uart_.commands.begin() + this->sent_, this->uart_.commands.end()),
            (std::vector<uint16_t>{0x00FF, 0x007A, 0x00FE}));
  this->sent_ = this->uart_.commands.size();
  this->uart_.queue({0x6E, 0x02, 0x64, 0x00, 0x62});  // on the way when the mode changed
  this->loop_at_(at += STEP_MS);
  EXPECT_EQ(this->uart_.commands.size(), this->sent_);
  at += 2500;
  this->uart_.queue({0x6E, 0x02, 0x64, 0x00, 0x62});
  this->loop_at_(at);
  this->run_init_(at + STEP_MS);
  EXPECT_EQ(std::vector<uint16_t>(this->uart_.commands.begin() + this->sent_, this->uart_.commands.end()),
            INIT_COMMANDS);
  EXPECT_EQ(this->uart_.frames.back().size(), 12u);                     // the end of configuration mode
  EXPECT_EQ(this->uart_.frames[this->uart_.frames.size() - 2][10], 1);  // standard output again
}

#ifdef USE_SENSOR
// An engineering frame: reported state, internal state, distance 100 cm, target gate 140 cm, the distance period of
// 32/256 s, the hold timer, the absence check length (units of 4 frames) and counter, and raw energy 10000 on every
// gate
static std::vector<uint8_t> engineering_frame(uint8_t state, uint8_t internal, uint16_t hold, uint16_t length,
                                              uint16_t counter) {
  std::vector<uint8_t> frame = {0xF4, 0xF3, 0xF2, 0xF1, 0x59, 0x00, 0x02, state, internal, 0x64, 0x00, 0x8C,
                                0x00, 12,   0,    0x00, 0x02, 32,   0,    32,    0,        10,   0};
  for (uint16_t value : {hold, length, counter})
    frame.insert(frame.end(), {static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8)});
  frame.insert(frame.end(), {0x00, 0x00});  // the unknown byte and the found-again flag
  for (uint8_t gate = 0; gate < 16; gate++)
    frame.insert(frame.end(), {0x10, 0x27, 0x00, 0x00});
  frame.insert(frame.end(), {0xF8, 0xF7, 0xF6, 0xF5});
  return frame;
}

// Engineering frames show the internal state, which tells the absence check apart, the hold time left and the absence
// check progress, besides the gate and energy of standard frames; a frame cut short is not read, and the timer
// sensors go unknown when another mode is picked
TEST_F(LD2410SWriteTest, EngineeringFramesShowTheTimers) {
  sensor::Sensor state, gate, energy, hold, absence;
  binary_sensor::BinarySensor presence;
  this->radar_.set_detection_state_sensor(&state);
  this->radar_.set_target_gate_sensor(&gate);
  this->radar_.set_energy_sensor(5, &energy);
  this->radar_.set_hold_remaining_sensor(&hold);
  this->radar_.set_absence_check_progress_sensor(&absence);
  this->radar_.set_has_target_binary_sensor(&presence);
  uint32_t at = this->run_init_(START_FAR_FROM_WRAP);
  auto queue = [&](const std::vector<uint8_t> &bytes) {
    this->uart_.queue(bytes);
    this->loop_at_(at += STEP_MS);
  };
  this->radar_.set_output_mode(OutputMode::OUTPUT_MODE_ENGINEERING);
  queue(engineering_frame(2, 2, 80, 6, 0));  // 80 frames of 1/8 s
  EXPECT_TRUE(presence.state);
  EXPECT_FLOAT_EQ(state.state, 2.0f);
  EXPECT_FLOAT_EQ(gate.state, 2.0f);
  EXPECT_FLOAT_EQ(energy.state, 40.0f);
  EXPECT_FLOAT_EQ(hold.state, 10.0f);
  EXPECT_FLOAT_EQ(absence.state, 0.0f);
  queue(engineering_frame(2, 3, 0, 6, 12));  // the module still reports presence during the absence check
  EXPECT_TRUE(presence.state);
  EXPECT_FLOAT_EQ(state.state, 3.0f);
  EXPECT_FLOAT_EQ(hold.state, 0.0f);
  EXPECT_FLOAT_EQ(absence.state, 50.0f);
  auto cut = engineering_frame(0, 0, 0, 6, 24);
  cut.erase(cut.end() - 8, cut.end() - 4);
  cut[4] = 0x55;
  queue(cut);
  EXPECT_FLOAT_EQ(state.state, 3.0f);
  EXPECT_FLOAT_EQ(absence.state, 50.0f);
  this->radar_.set_output_mode(OutputMode::OUTPUT_MODE_STANDARD);
  EXPECT_TRUE(std::isnan(hold.state));
  EXPECT_TRUE(std::isnan(absence.state));
  EXPECT_FLOAT_EQ(energy.state, 40.0f);
}
#endif

#ifdef USE_LD2410S_STATE_LOCK
// A lock and an unlock each write only the state lock parameter in a session of their own; presence follows the
// module at once, without the hold of other sessions
TEST_F(LD2410SWriteTest, StateLockWritesOnlyItsParameter) {
  binary_sensor::BinarySensor presence;
  this->radar_.set_has_target_binary_sensor(&presence);
  uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->uart_.queue({0x6E, 0x02, 0x64, 0x00, 0x62});
  this->loop_at_(now += STEP_MS);
  ASSERT_TRUE(presence.state);
  for (const auto &[lock, value] : std::vector<std::pair<bool, uint8_t>>{{true, 0x11}, {false, 0x00}}) {
    this->sent_ = this->uart_.commands.size();
    if (lock) {
      this->radar_.lock_state(1);
    } else {
      this->radar_.unlock_state();
    }
    for (int pass = 0; pass < 6; pass++)
      this->loop_at_(now += STEP_MS);
    ASSERT_EQ(std::vector<uint16_t>(this->uart_.commands.begin() + this->sent_, this->uart_.commands.end()),
              (std::vector<uint16_t>{0x00FF, 0x0070, 0x00FE}));
    const auto &frame = this->uart_.frames[this->sent_ + 1];
    EXPECT_EQ(frame, (std::vector<uint8_t>{0xFD, 0xFC, 0xFB, 0xFA, 0x08, 0x00, 0x70, 0x00, 0x00, 0x00, value, 0x00,
                                           0x00, 0x00, 0x04, 0x03, 0x02, 0x01}));
  }
  this->uart_.queue({0x6E, 0x11, 0x00, 0x00, 0x62});  // locked in state 1: no presence, at once
  this->loop_at_(now + STEP_MS);
  EXPECT_FALSE(presence.state);
}

// A state outside 0 to 3, which a lambda in the action can return, is refused and writes nothing
TEST_F(LD2410SWriteTest, StateLockOutsideTheStatesIsRefused) {
  const uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  for (uint8_t state : {4, 240})
    this->radar_.lock_state(state);
  EXPECT_TRUE(this->write_from_(now + STEP_MS, 6).empty());
}

// A lock right after a settings write ends the presence hold that write started
TEST_F(LD2410SWriteTest, StateLockEndsAPresenceHold) {
  binary_sensor::BinarySensor presence;
  this->radar_.set_has_target_binary_sensor(&presence);
  uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->uart_.queue({0x6E, 0x02, 0x64, 0x00, 0x62});
  this->loop_at_(now += STEP_MS);
  ASSERT_TRUE(presence.state);
  ASSERT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_NO_DELAY, 30));
  this->sent_ = this->uart_.commands.size();
  now += WRITE_DELAY_MS;
  for (int pass = 0; pass < 8; pass++)
    this->loop_at_(now += STEP_MS);
  ASSERT_EQ(std::vector<uint16_t>(this->uart_.commands.begin() + this->sent_, this->uart_.commands.end()),
            WRITE_COMMANDS);
  this->uart_.queue({0x6E, 0x00, 0x00, 0x00, 0x62});  // nobody there, hidden by the hold the write started
  this->loop_at_(now += STEP_MS);
  ASSERT_TRUE(presence.state);
  this->radar_.lock_state(1);
  for (int pass = 0; pass < 6; pass++)
    this->loop_at_(now += STEP_MS);
  this->uart_.queue({0x6E, 0x11, 0x00, 0x00, 0x62});
  this->loop_at_(now + STEP_MS);
  EXPECT_FALSE(presence.state);
}
#endif
#endif

#if defined(USE_LD2410S_THRESHOLDS) && defined(USE_NUMBER)
static const std::vector<uint16_t> THRESHOLD_READS = {0x0073, 0x0075, 0x0077, 0x0079};
static constexpr size_t gate_key_pos(size_t entry) { return 8 + entry * 6; }

// The numbers show the module's tables; changes within 1 s go out in one session that writes only the changed gates
// of the changed tables and reads all four back
TEST_F(LD2410SWriteTest, ThresholdNumbersWriteOnlyChangedGates) {
  TestNumber gate3_trigger, gate5_trigger, gate7_still;
  this->radar_.set_threshold_number(Threshold::THRESHOLD_TRIGGER, 3, &gate3_trigger);
  this->radar_.set_threshold_number(Threshold::THRESHOLD_TRIGGER, 5, &gate5_trigger);
  this->radar_.set_threshold_number(Threshold::THRESHOLD_STILL, 7, &gate7_still);
  uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  ASSERT_EQ(this->uart_.commands, INIT_COMMANDS);
  EXPECT_EQ(gate3_trigger.state, 53);
  EXPECT_EQ(gate7_still.state, 37);
  this->sent_ = this->uart_.commands.size();
  this->radar_.control_threshold(&gate3_trigger, 70);
  this->write_from_(now += STEP_MS, 1);
  this->radar_.control_threshold(&gate5_trigger, 20);
  this->radar_.control_threshold(&gate7_still, 33);
  EXPECT_TRUE(this->write_from_(now += STEP_MS, 2).empty());  // within 1 s of the last change
  std::vector<uint16_t> expected = {0x00FF, 0x0072, 0x0078};
  expected.insert(expected.end(), THRESHOLD_READS.begin(), THRESHOLD_READS.end());
  expected.push_back(0x00FE);
  ASSERT_EQ(this->write_from_(now + WRITE_DELAY_MS, 20), expected);
  const auto &trigger = this->uart_.frames[this->sent_ + 1];
  ASSERT_EQ(trigger.size(), 12u + 2 * 6);
  EXPECT_EQ(trigger[gate_key_pos(0)], 3);
  EXPECT_EQ(trigger[gate_key_pos(0) + 2], 70);
  EXPECT_EQ(trigger[gate_key_pos(1)], 5);
  EXPECT_EQ(trigger[gate_key_pos(1) + 2], 20);
  const auto &still = this->uart_.frames[this->sent_ + 2];
  ASSERT_EQ(still.size(), 12u + 6);
  EXPECT_EQ(still[gate_key_pos(0)], 7);
  EXPECT_EQ(still[gate_key_pos(0) + 2], 33);
}

// A change made after the write of its table went out is kept by the read-back and written in a session of its own
TEST_F(LD2410SWriteTest, ThresholdChangedDuringItsWriteIsWrittenAgain) {
  TestNumber gate3_hold;
  this->radar_.set_threshold_number(Threshold::THRESHOLD_HOLD, 3, &gate3_hold);
  uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  this->radar_.control_threshold(&gate3_hold, 60);
  now += WRITE_DELAY_MS;
  for (int pass = 0; pass < 10 && this->uart_.commands.back() != 0x0076; pass++)
    this->write_from_(now += STEP_MS, 1);
  ASSERT_EQ(this->uart_.commands.back(), 0x0076);  // sent, its acknowledgement not taken yet
  this->radar_.control_threshold(&gate3_hold, 61);
  const auto sent = this->write_from_(now + STEP_MS, 40);
  EXPECT_EQ(std::count(sent.begin(), sent.end(), 0x0076), 2);
  uint8_t last_written = 0;
  for (const auto &frame : this->uart_.frames) {
    if (frame[6] == 0x76)
      last_written = frame[gate_key_pos(0) + 2];
  }
  EXPECT_EQ(last_written, 61);
}

// After a factory reset press a change is compared with the factory value: one equal to the old value is written
TEST_F(LD2410SWriteTest, ThresholdChangeAfterAFactoryResetPressIsKept) {
  TestNumber gate3_trigger;
  this->radar_.set_threshold_number(Threshold::THRESHOLD_TRIGGER, 3, &gate3_trigger);
  const uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  ASSERT_EQ(gate3_trigger.state, 53);
  this->sent_ = this->uart_.commands.size();
  this->radar_.factory_reset();
  EXPECT_EQ(gate3_trigger.state, 34);  // the factory value
  this->radar_.control_threshold(&gate3_trigger, 53);
  this->write_from_(now + STEP_MS, 60);
  uint8_t last_written = 0;
  for (const auto &frame : this->uart_.frames) {
    if (frame[6] == 0x72 && frame.size() == 12u + 6)  // a write of this gate only, after the reset's full table
      last_written = frame[gate_key_pos(0) + 2];
  }
  EXPECT_EQ(last_written, 53);
}

// A read-back with a value out of range disables the table, and a change still waiting for it is not written
TEST_F(LD2410SWriteTest, OutOfRangeThresholdReadDropsAWaitingChange) {
  TestNumber gate3_hold;
  this->radar_.set_threshold_number(Threshold::THRESHOLD_HOLD, 3, &gate3_hold);
  uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  this->radar_.control_threshold(&gate3_hold, 60);
  now += WRITE_DELAY_MS;
  for (int pass = 0; pass < 10 && this->uart_.commands.back() != 0x0076; pass++)
    this->write_from_(now += STEP_MS, 1);
  ASSERT_EQ(this->uart_.commands.back(), 0x0076);
  this->uart_.threshold_out_of_range = true;
  this->radar_.control_threshold(&gate3_hold, 61);
  const auto sent = this->write_from_(now + STEP_MS, 40);
  EXPECT_EQ(std::count(sent.begin(), sent.end(), 0x0076), 1);
  EXPECT_TRUE(std::isnan(gate3_hold.state));
}

// A threshold equal to the module's writes nothing
TEST_F(LD2410SWriteTest, EqualThresholdWritesNothing) {
  TestNumber gate3_trigger;
  this->radar_.set_threshold_number(Threshold::THRESHOLD_TRIGGER, 3, &gate3_trigger);
  const uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  this->radar_.control_threshold(&gate3_trigger, 53);
  EXPECT_TRUE(this->write_from_(now + WRITE_DELAY_MS, 6).empty());
}

// A threshold change refused before the table is read shows unknown again instead of the value never written
TEST_F(LD2410SWriteTest, RefusedThresholdChangeShowsUnknown) {
  TestNumber gate3_trigger;
  this->radar_.set_threshold_number(Threshold::THRESHOLD_TRIGGER, 3, &gate3_trigger);
  int published = 0;
  gate3_trigger.add_on_state_callback([&published](float) { published++; });
  this->radar_.control_threshold(&gate3_trigger, 70);
  EXPECT_EQ(published, 1);
  EXPECT_TRUE(std::isnan(gate3_trigger.state));
}

// A rejected write is not sent again: the init reads the module's values back and the numbers show them
TEST_F(LD2410SWriteTest, RejectedThresholdWriteReadsTheModuleBack) {
  TestNumber gate3_trigger;
  this->radar_.set_threshold_number(Threshold::THRESHOLD_TRIGGER, 3, &gate3_trigger);
  const uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  this->uart_.reject = 0x0072;
  this->radar_.control_threshold(&gate3_trigger, 70);
  std::vector<uint16_t> expected = {0x00FF, 0x0072};
  expected.insert(expected.end(), INIT_COMMANDS.begin(), INIT_COMMANDS.end());
  EXPECT_EQ(this->write_from_(now + WRITE_DELAY_MS, 30), expected);
  EXPECT_EQ(gate3_trigger.state, 53);
}

#ifdef USE_LD2410S_WAKE_UP_EXTENSION
// The undocumented wake-up range extension (key 0x0001) is read and written with the other parameters
TEST_F(LD2410SWriteTest, WakeUpRangeExtensionIsAParameter) {
  const uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  ASSERT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_WAKE_UP_RANGE_EXTENSION, 6));
  ASSERT_EQ(this->write_from_(now + WRITE_DELAY_MS, 8), WRITE_COMMANDS);
  const auto &frame = this->uart_.frames[this->sent_ + 1];
  EXPECT_EQ(frame[gate_key_pos(6)], 0x01);
  EXPECT_EQ(frame[gate_key_pos(6) + 2], 6);
}
#endif
#endif

#if defined(USE_LD2410S_ABSENCE_CHECK) && defined(USE_NUMBER)
// The absence check length is set in whole seconds and written in the module's units of about 1.03 s;
// 17 s and 51 s fall between two units, so the number shows the length the module got
TEST_F(LD2410SWriteTest, AbsenceCheckSecondsAndUnits) {
  TestNumber absence;
  this->radar_.set_number(Parameter::PARAMETER_ABSENCE_CHECK, &absence);
  uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  EXPECT_FLOAT_EQ(absence.state, 6.0f);  // 6 units, the factory length
  for (const auto &[seconds, units, shown] :
       std::vector<std::tuple<float, uint8_t, float>>{{1, 1, 1}, {17, 17, 18}, {51, 50, 52}, {60, 58, 60}}) {
    this->sent_ = this->uart_.commands.size();
    this->radar_.control_number(&absence, seconds);
    EXPECT_FLOAT_EQ(absence.state, shown);
    ASSERT_EQ(this->write_from_(now += WRITE_DELAY_MS, 8), WRITE_COMMANDS);
    now += 8 * STEP_MS;
    const auto &frame = this->uart_.frames[this->sent_ + 1];
    const size_t entry = static_cast<size_t>(Parameter::PARAMETER_ABSENCE_CHECK);
    EXPECT_EQ(frame[8 + entry * 6], 0x07);
    EXPECT_EQ(frame[8 + entry * 6 + 2], units);
  }
}
#endif

#if defined(USE_LD2410S_CALIBRATION_FACTORS)
// The confirm and still calibration factors are read and written with the other parameters
TEST_F(LD2410SWriteTest, CalibrationFactorsAreParameters) {
  const uint32_t now = this->run_init_(START_FAR_FROM_WRAP);
  this->sent_ = this->uart_.commands.size();
  ASSERT_TRUE(this->radar_.set_parameter(Parameter::PARAMETER_STILL_FACTOR, 3));
  ASSERT_EQ(this->write_from_(now + WRITE_DELAY_MS, 8), WRITE_COMMANDS);
  const auto &frame = this->uart_.frames[this->sent_ + 1];
  const size_t confirm = static_cast<size_t>(Parameter::PARAMETER_CONFIRM_FACTOR);
  const size_t still = static_cast<size_t>(Parameter::PARAMETER_STILL_FACTOR);
  EXPECT_EQ(frame[8 + confirm * 6], 0x04);
  EXPECT_EQ(frame[8 + confirm * 6 + 2], 2);
  EXPECT_EQ(frame[8 + still * 6], 0x09);
  EXPECT_EQ(frame[8 + still * 6 + 2], 3);
}
#endif

#ifdef USE_LD2410S_SERIAL_NUMBER
// The serial number is read in the init; trailing zero bytes are cut, and a length above 32 is not shown
TEST_F(LD2410SWriteTest, SerialNumberIsRead) {
  text_sensor::TextSensor serial;
  this->radar_.set_serial_number_text_sensor(&serial);
  this->run_init_(START_FAR_FROM_WRAP);
  EXPECT_EQ(this->uart_.commands, INIT_COMMANDS);
  EXPECT_EQ(serial.get_state(), "ICL_LP");
}

// Bytes that are not printable, such as an erased page, end the text
TEST_F(LD2410SWriteTest, SerialNumberStopsAtAByteNotPrintable) {
  text_sensor::TextSensor serial;
  this->radar_.set_serial_number_text_sensor(&serial);
  this->uart_.serial = {'A', 'B', 0xFF, 'C'};
  this->run_init_(START_FAR_FROM_WRAP);
  EXPECT_EQ(serial.get_state(), "AB");
}

TEST_F(LD2410SWriteTest, OverlongSerialNumberIsNotShown) {
  text_sensor::TextSensor serial;
  this->radar_.set_serial_number_text_sensor(&serial);
  this->uart_.serial.assign(40, 'A');
  this->run_init_(START_FAR_FROM_WRAP);
  EXPECT_EQ(this->uart_.commands, INIT_COMMANDS);  // the init goes on
  EXPECT_FALSE(serial.has_state());
}
#endif

}  // namespace esphome::ld2410s::testing
