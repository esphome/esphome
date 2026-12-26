#include "../common.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <thread>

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

TEST(PZEMACTest, ChecksPlausibilityBoundaries) {
  struct BoundaryCase {
    size_t reg;
    uint32_t raw_value;
    bool two_words;
    bool accepted;
  };
  const BoundaryCase cases[] = {
      {0, 4500, false, true},  {0, 4501, false, false},  {1, 100000, true, true}, {1, 100001, true, false},
      {3, 450000, true, true}, {3, 450001, true, false}, {7, 449, false, false},  {7, 450, false, true},
      {7, 650, false, true},   {7, 651, false, false},   {8, 100, false, true},   {8, 101, false, false},
      {9, 0, false, true},     {9, 0xFFFF, false, true}, {9, 1, false, false},
  };
  for (const auto &test_case : cases) {
    SCOPED_TRACE(::testing::Message() << "register " << test_case.reg << ", raw value " << test_case.raw_value);
    Harness h;
    h.poll_ok();
    auto frame = VALID_FRAME;
    frame[test_case.reg] = static_cast<uint16_t>(test_case.raw_value);
    if (test_case.two_words) {
      frame[test_case.reg + 1] = static_cast<uint16_t>(test_case.raw_value >> 16);
    }
    h.meter.on_read_input_registers(0, frame, std::nullopt);
    h.expect_updates(test_case.accepted ? 2 : 1, test_case.accepted ? 2 : 1);
    EXPECT_EQ(h.meter.status_has_warning(), !test_case.accepted);
    if (!test_case.accepted) {
      h.expect_valid_readings();
    }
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

TEST(PZEMACTest, DefaultTimeoutBehaviorDoesNotRepublishReadings) {
  Harness h;
  h.meter.set_update_interval(1);
  h.poll_ok();
  std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_FALSE(h.meter.on_no_response(READ_REQUEST));
  h.meter.on_error(READ_REQUEST, modbus::ExceptionCode::ILLEGAL_DATA_ADDRESS);
  h.meter.on_response(READ_REQUEST, SHORT_RESPONSE);
  h.expect_updates(1, 1);
  h.expect_valid_readings();
  EXPECT_TRUE(h.meter.status_has_warning());
  h.poll_ok();
  EXPECT_FALSE(h.meter.status_has_warning());
  h.expect_updates(2, 2);
}

TEST(PZEMACTest, EnabledTimeoutRepeatsZerosAndRecovers) {
  Harness h;
  h.meter.set_zero_on_timeout(true);
  h.meter.set_update_interval(1000);
  h.poll_ok();

  // The host's millis() uses real time. Leave a margin on both sides of the two-interval deadline.
  std::this_thread::sleep_for(std::chrono::milliseconds(1500));
  EXPECT_FALSE(h.meter.on_no_response(READ_REQUEST));
  h.expect_updates(1, 1);
  h.expect_valid_readings();
  EXPECT_TRUE(h.meter.status_has_warning());

  std::this_thread::sleep_for(std::chrono::milliseconds(600));
  EXPECT_FALSE(h.meter.on_no_response(READ_REQUEST));
  h.expect_updates(2, 1);
  h.expect_zeros();

  // Count publications, not just the stored state: filters may discard the first zero.
  EXPECT_FALSE(h.meter.on_no_response(READ_REQUEST));
  h.expect_updates(3, 1);
  h.expect_zeros();
  EXPECT_FLOAT_EQ(h.energy.value.state, 77881.0f);

  // A rejected reply restarts the silence timer without updating any sensor.
  h.meter.on_response(READ_REQUEST, SHORT_RESPONSE);
  h.expect_updates(3, 1);
  EXPECT_TRUE(h.meter.status_has_warning());
  EXPECT_FALSE(h.meter.on_no_response(READ_REQUEST));
  h.expect_updates(3, 1);

  h.poll_ok();
  EXPECT_FALSE(h.meter.status_has_warning());
  h.expect_updates(4, 2);
  h.expect_valid_readings();
  EXPECT_FALSE(h.meter.on_no_response(READ_REQUEST));
  h.expect_updates(4, 2);
}

TEST(PZEMACTest, RejectedRepliesDoNotPublishFallback) {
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
    h.meter.set_update_interval(1);
    h.meter.set_zero_on_timeout(true);
    h.poll_ok();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));

    test_case.send(h.meter);
    EXPECT_TRUE(h.meter.status_has_warning());
    h.expect_updates(1, 1);
    h.expect_valid_readings();
  }
}

TEST(PZEMACTest, TimeoutBeforeFirstValidMeasurement) {
  Harness h;
  h.meter.set_zero_on_timeout(true);
  EXPECT_FALSE(h.meter.on_no_response(READ_REQUEST));
  h.expect_updates(0, 0);
  h.meter.set_update_interval(1);
  std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_FALSE(h.meter.on_no_response(READ_REQUEST));
  h.expect_updates(1, 0);
  h.expect_zeros();
  EXPECT_FALSE(h.energy.value.has_state());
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

TEST(PZEMACTest, DisabledPollerDoesNotPublishFallback) {
  Harness h;
  h.meter.set_zero_on_timeout(true);
  h.meter.set_update_interval(SCHEDULER_DONT_RUN);
  h.poll_ok();
  EXPECT_FALSE(h.meter.on_no_response(READ_REQUEST));
  h.expect_updates(1, 1);
  h.expect_valid_readings();
}

TEST(PZEMACTest, EnergyResetFailuresDoNotInvalidateMeasurements) {
  Harness h;
  h.meter.set_zero_on_timeout(true);
  h.meter.set_update_interval(1);
  h.poll_ok();
  std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_FALSE(h.meter.on_no_response(RESET_REQUEST));
  h.meter.on_error(RESET_REQUEST, modbus::ExceptionCode::ILLEGAL_FUNCTION);
  h.expect_updates(1, 1);
  h.expect_valid_readings();
  EXPECT_FALSE(h.meter.status_has_warning());
}

}  // namespace esphome::pzemac::testing
