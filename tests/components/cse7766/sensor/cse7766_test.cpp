#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "esphome/components/cse7766/cse7766.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "../common.h"

namespace esphome::cse7766::testing {

namespace {

// Coefficients and cycles taken from a Sonoff S60 (CSE7759B). With this power coefficient a power
// cycle of 2507613 is about 2.16 W, and the cycle register advances by about 1050000 per second.
constexpr uint32_t VOLTAGE_COEFF = 0x030BB0;
constexpr uint32_t VOLTAGE_CYCLE = 0x000352;
constexpr uint32_t CURRENT_COEFF = 0x004137;
constexpr uint32_t CURRENT_CYCLE = 0x053339;
constexpr uint32_t POWER_COEFF = 5425000;
constexpr uint32_t LOW_LOAD_CYCLE = 2507613;
constexpr uint32_t SHORT_CYCLE = 900000;  // about 6 W, just under 1 s
constexpr uint32_t HIGH_LOAD_CYCLE = 2000;
constexpr uint32_t ONE_SECOND_WAIT = 1078140;  // about one second since the last pulse
constexpr uint16_t CF_PULSES = 0x0B81;

constexpr uint8_t HEADER_OK = 0x55;
constexpr uint8_t HEADER_POWER_CYCLE_EXCEEDS_RANGE = 0xF2;
constexpr uint8_t HEADER_NOT_CALIBRATED = 0xAA;
constexpr uint8_t ADJ_NEW_POWER = 0x71;
constexpr uint8_t ADJ_NO_NEW_POWER = 0x61;

std::array<uint8_t, 24> make_frame(uint8_t header, uint32_t power_cycle, uint8_t adj) {
  std::array<uint8_t, 24> frame{header, 0x5A};
  uint8_t *p = frame.data() + 2;
  for (uint32_t value : {VOLTAGE_COEFF, VOLTAGE_CYCLE, CURRENT_COEFF, CURRENT_CYCLE, POWER_COEFF, power_cycle})
    p = put_be24(p, value);
  *p++ = adj;
  p = put_be16(p, CF_PULSES);
  *p = sum_bytes(frame.data() + 2, 21);
  return frame;
}

class CSE7766Test : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sut_.set_uart_parent(&this->uart_);
    this->sut_.set_power_sensor(&this->power_);
  }

  float feed_(uint8_t header, uint32_t power_cycle, uint8_t adj) {
    const auto frame = make_frame(header, power_cycle, adj);
    this->uart_.push_rx({frame.begin(), frame.end()});
    this->sut_.loop();
    return this->power_.state;
  }

  MockUARTComponent uart_;
  CSE7766Component sut_;
  sensor::Sensor power_;
};

}  // namespace

TEST_F(CSE7766Test, NewMeasurementIsReported) {
  EXPECT_NEAR(this->feed_(HEADER_OK, LOW_LOAD_CYCLE, ADJ_NEW_POWER), 2.163f, 0.001f);
}

// At low load one power cycle spans many frames. Frames in between carry the last cycle or the
// time since the last pulse, and must not be reported as 0 W.
TEST_F(CSE7766Test, LowLoadKeepsLastMeasurementBetweenPulses) {
  this->feed_(HEADER_OK, LOW_LOAD_CYCLE, ADJ_NEW_POWER);
  EXPECT_NEAR(this->feed_(HEADER_OK, LOW_LOAD_CYCLE, ADJ_NO_NEW_POWER), 2.163f, 0.001f);
  EXPECT_NEAR(this->feed_(HEADER_OK, ONE_SECOND_WAIT, ADJ_NO_NEW_POWER), 2.163f, 0.001f);
  EXPECT_NEAR(this->feed_(HEADER_OK, 4900000, ADJ_NO_NEW_POWER), 2.163f, 0.001f);
}

// Below 1 s the chip does not send waiting times in normal operation, so such a frame
// means the pulse is overdue and 0 W is reported at once
TEST_F(CSE7766Test, ShortCycleReportsZeroWithoutNewMeasurement) {
  this->feed_(HEADER_OK, SHORT_CYCLE, ADJ_NEW_POWER);
  EXPECT_EQ(this->feed_(HEADER_OK, 1050000, ADJ_NO_NEW_POWER), 0.0f);
}

TEST_F(CSE7766Test, OverduePulseReportsZero) {
  this->feed_(HEADER_OK, LOW_LOAD_CYCLE, ADJ_NEW_POWER);
  EXPECT_EQ(this->feed_(HEADER_OK, 2 * LOW_LOAD_CYCLE + 1, ADJ_NO_NEW_POWER), 0.0f);
  // Stays 0 even when a later frame shows a short cycle again, until a new measurement arrives
  EXPECT_EQ(this->feed_(HEADER_OK, 1000000, ADJ_NO_NEW_POWER), 0.0f);
}

// A large load switching off: the first frame without a new measurement already shows about one
// second since the last pulse, far beyond the 2 ms cycle, so 0 W is reported at once.
TEST_F(CSE7766Test, HighLoadSwitchingOffReportsZeroAtOnce) {
  EXPECT_NEAR(this->feed_(HEADER_OK, HIGH_LOAD_CYCLE, ADJ_NEW_POWER), 2712.5f, 0.1f);
  EXPECT_EQ(this->feed_(HEADER_OK, 1072601, ADJ_NO_NEW_POWER), 0.0f);
}

TEST_F(CSE7766Test, NoMeasurementYetReportsZero) {
  EXPECT_EQ(this->feed_(HEADER_OK, ONE_SECOND_WAIT, ADJ_NO_NEW_POWER), 0.0f);
}

TEST_F(CSE7766Test, PowerCycleExceedsRangeReportsZero) {
  this->feed_(HEADER_OK, LOW_LOAD_CYCLE, ADJ_NEW_POWER);
  EXPECT_EQ(this->feed_(HEADER_POWER_CYCLE_EXCEEDS_RANGE, 9000000, ADJ_NO_NEW_POWER), 0.0f);
  EXPECT_EQ(this->feed_(HEADER_OK, ONE_SECOND_WAIT, ADJ_NO_NEW_POWER), 0.0f);
}

// Frames that report an error carry no measurements, so the warning stays set until a valid frame
TEST_F(CSE7766Test, ErrorFramesKeepTheWarningUntilAValidFrame) {
  this->feed_(HEADER_NOT_CALIBRATED, LOW_LOAD_CYCLE, ADJ_NEW_POWER);
  EXPECT_TRUE(this->sut_.status_has_warning());
  // Voltage cycle, current cycle and coefficient storage faults
  for (uint8_t header : {0xF8, 0xF4, 0xF1}) {
    this->feed_(header, LOW_LOAD_CYCLE, ADJ_NEW_POWER);
    EXPECT_TRUE(this->sut_.status_has_warning());
  }
  this->feed_(HEADER_OK, LOW_LOAD_CYCLE, ADJ_NEW_POWER);
  EXPECT_FALSE(this->sut_.status_has_warning());
}

// A power cycle out of range is a valid frame meaning 0 W, not an error
TEST_F(CSE7766Test, PowerCycleExceedsRangeIsNotAWarning) {
  this->feed_(HEADER_POWER_CYCLE_EXCEEDS_RANGE, 9000000, ADJ_NO_NEW_POWER);
  EXPECT_FALSE(this->sut_.status_has_warning());
}

// A first header byte from before a gap must not start a frame whose own first byte was lost
TEST_F(CSE7766Test, HeaderByteBeforeGapIsDropped) {
  {
    LoopBlockingGuard clock{nullptr, nullptr, 1000};
    this->uart_.push_rx({HEADER_OK});
    this->sut_.loop();
  }
  const auto frame = make_frame(HEADER_OK, LOW_LOAD_CYCLE, ADJ_NEW_POWER);
  LoopBlockingGuard clock{nullptr, nullptr, 1600};
  this->uart_.push_rx({frame.begin() + 1, frame.end()});
  this->sut_.loop();
  EXPECT_TRUE(std::isnan(this->power_.state));
}

// Bytes before a frame that look like the start of one must not cost the frame
class CSE7766PrefixTest : public CSE7766Test, public ::testing::WithParamInterface<std::vector<uint8_t>> {};

TEST_P(CSE7766PrefixTest, FrameAfterPrefixIsReported) {
  this->uart_.push_rx(GetParam());
  EXPECT_NEAR(this->feed_(HEADER_OK, LOW_LOAD_CYCLE, ADJ_NEW_POWER), 2.163f, 0.001f);
}

INSTANTIATE_TEST_SUITE_P(Prefixes, CSE7766PrefixTest,
                         ::testing::Values(
                             // A repeated first header byte
                             std::vector<uint8_t>{HEADER_OK},
                             // The start of a frame cut short, so the real one begins inside a rejected frame
                             std::vector<uint8_t>{HEADER_OK, 0x5A, 0x03, 0x0B, 0xB0, 0x00, 0x03, 0x52},
                             // The same with another status, which must not stick to the recovered frame
                             std::vector<uint8_t>{HEADER_NOT_CALIBRATED, 0x5A, 0x03, 0x0B, 0xB0, 0x00, 0x03, 0x52}));

// A checksum of 0x55 must not stand in for the first header byte of a frame that lost it
TEST_F(CSE7766Test, ChecksumIsNotTheNextHeader) {
  uint32_t cycle = LOW_LOAD_CYCLE;
  while (make_frame(HEADER_OK, cycle, ADJ_NEW_POWER)[23] != HEADER_OK)
    cycle++;
  const float first = this->feed_(HEADER_OK, cycle, ADJ_NEW_POWER);
  ASSERT_FALSE(std::isnan(first));
  const auto frame = make_frame(HEADER_NOT_CALIBRATED, SHORT_CYCLE, ADJ_NEW_POWER);
  this->uart_.push_rx({frame.begin() + 1, frame.end()});
  this->sut_.loop();
  EXPECT_EQ(this->power_.state, first);
}

}  // namespace esphome::cse7766::testing
