#include "../common.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "esphome/components/logger/logger.h"
#include "esphome/core/application.h"

namespace esphome::pzemac::testing {

TEST(PZEMACTest, DecodesValidFrame) {
  Harness h;
  h.poll_ok();
  h.expect_updates(1, 1);
  h.expect_valid_readings();
  EXPECT_FALSE(h.meter.status_has_warning());
}

struct BoundaryCase {
  size_t reg;
  uint32_t raw_value;
  size_t words;
};

// Writes the low word, and for two-register readings the high word after it.
static std::array<uint16_t, 10> frame_with(const BoundaryCase &test_case) {
  auto frame = VALID_FRAME;
  const uint16_t words[] = {static_cast<uint16_t>(test_case.raw_value),
                            static_cast<uint16_t>(test_case.raw_value >> 16)};
  std::copy_n(words, test_case.words, frame.begin() + test_case.reg);
  return frame;
}

TEST(PZEMACTest, AcceptsReadingsAtPlausibilityLimits) {
  const BoundaryCase cases[] = {
      {0, 4500, 1}, {1, 100000, 2}, {3, 450000, 2}, {5, 9999990, 2}, {7, 450, 1},
      {7, 650, 1},  {8, 100, 1},    {9, 0, 1},      {9, 0xFFFF, 1},
  };
  for (const auto &test_case : cases) {
    SCOPED_TRACE(::testing::Message() << "register " << test_case.reg << ", raw value " << test_case.raw_value);
    Harness h;
    h.poll_ok();
    h.meter.on_read_input_registers(0, frame_with(test_case), std::nullopt);
    h.expect_updates(2, 2);
    EXPECT_FALSE(h.meter.status_has_warning());
  }
}

TEST(PZEMACTest, RejectsReadingsPastPlausibilityLimits) {
  const BoundaryCase cases[] = {
      {0, 4501, 1}, {1, 100001, 2}, {3, 450001, 2}, {7, 449, 1}, {7, 651, 1}, {8, 101, 1}, {9, 1, 1},
  };
  for (const auto &test_case : cases) {
    SCOPED_TRACE(::testing::Message() << "register " << test_case.reg << ", raw value " << test_case.raw_value);
    Harness h;
    h.poll_ok();
    h.meter.on_read_input_registers(0, frame_with(test_case), std::nullopt);
    h.expect_updates(1, 1);
    EXPECT_TRUE(h.meter.status_has_warning());
    h.expect_valid_readings();
  }
}

// Energy past the meter's range drops only the energy reading; the counter may run on past it
TEST(PZEMACTest, ImplausibleEnergyKeepsOtherReadings) {
  const BoundaryCase cases[] = {{5, 9999991, 2}, {5, 9999999, 2}, {5, 0xFFFFFFFF, 2}};
  for (const auto &test_case : cases) {
    SCOPED_TRACE(::testing::Message() << "raw energy " << test_case.raw_value);
    Harness h;
    h.poll_ok();
    h.meter.on_read_input_registers(0, frame_with(test_case), std::nullopt);
    h.expect_updates(2, 1);
    EXPECT_TRUE(h.meter.status_has_warning());
    h.expect_valid_readings();
  }
}

TEST(PZEMACTest, RejectsIncompleteFramesWithoutPublishing) {
  Harness h;
  h.meter.on_read_input_registers(0, std::span<const uint16_t>(VALID_FRAME).first(9), std::nullopt);
  EXPECT_TRUE(h.meter.status_has_warning());
  h.expect_updates(0, 0);
  h.meter.on_read_input_registers(1, VALID_FRAME, std::nullopt);
  h.expect_updates(0, 0);
  h.poll_ok();
  EXPECT_FALSE(h.meter.status_has_warning());
  h.expect_updates(1, 1);
  h.expect_valid_readings();
}

TEST(PZEMACTest, TimeoutWarnsWithoutRepublishingReadings) {
  Harness h;
  h.poll_ok();
  EXPECT_FALSE(h.meter.on_no_response(READ_REQUEST));
  h.expect_updates(1, 1);
  h.expect_valid_readings();
  EXPECT_TRUE(h.meter.status_has_warning());
  h.poll_ok();
  EXPECT_FALSE(h.meter.status_has_warning());
  h.expect_updates(2, 2);
}

TEST(PZEMACTest, RejectedRepliesWarnWithoutPublishing) {
  struct ReplyCase {
    const char *name;
    void (*send)(PZEMAC &meter);
  };
  const ReplyCase cases[] = {
      {"short Modbus reply", [](PZEMAC &meter) { meter.on_response(READ_REQUEST, SHORT_RESPONSE); }},
      {"Modbus exception",
       [](PZEMAC &meter) { meter.on_error(READ_REQUEST, modbus::ExceptionCode::ILLEGAL_DATA_ADDRESS); }},
      {"implausible voltage",
       [](PZEMAC &meter) {
         auto frame = VALID_FRAME;
         frame[0] = 4501;
         meter.on_read_input_registers(0, frame, std::nullopt);
       }},
  };
  for (const auto &test_case : cases) {
    SCOPED_TRACE(test_case.name);
    Harness h;
    h.poll_ok();

    test_case.send(h.meter);
    EXPECT_TRUE(h.meter.status_has_warning());
    h.expect_updates(1, 1);
    h.expect_valid_readings();
  }
}

TEST(PZEMACTest, LogsFirstFailureChangesAndFiveSecondRepeats) {
  Harness h;
  auto capture = [](uint32_t now, auto action) {
    LoopBlockingGuard{nullptr, nullptr, now};
    const uint32_t baud_rate = logger::global_logger->get_baud_rate();
    logger::global_logger->set_baud_rate(115200);
    ::testing::internal::CaptureStdout();
    action();
    auto log = ::testing::internal::GetCapturedStdout();
    logger::global_logger->set_baud_rate(baud_rate);
    return log;
  };
  const auto timeout = [&h] { h.meter.on_no_response(READ_REQUEST); };
  const auto malformed = [&h] { h.meter.on_response(READ_REQUEST, SHORT_RESPONSE); };
  const char *timeout_message = "Measurement response timeout";
  const char *malformed_message = "Ignoring malformed measurement response";
  EXPECT_NE(capture(0, timeout).find(timeout_message), std::string::npos);
  EXPECT_EQ(capture(4999, timeout).find(timeout_message), std::string::npos);
  EXPECT_NE(capture(5000, timeout).find(timeout_message), std::string::npos);
  EXPECT_NE(capture(5500, malformed).find(malformed_message), std::string::npos);
  EXPECT_EQ(capture(6000, malformed).find(malformed_message), std::string::npos);
  h.poll_ok();
  EXPECT_NE(capture(6500, malformed).find(malformed_message), std::string::npos);
}

TEST(PZEMACTest, EnergyResetFailuresDoNotInvalidateMeasurements) {
  Harness h;
  h.poll_ok();
  EXPECT_FALSE(h.meter.on_no_response(RESET_REQUEST));
  h.meter.on_error(RESET_REQUEST, modbus::ExceptionCode::ILLEGAL_FUNCTION);
  h.expect_updates(1, 1);
  h.expect_valid_readings();
  EXPECT_FALSE(h.meter.status_has_warning());
}

}  // namespace esphome::pzemac::testing
