#include "esphome/components/uart/uart_component_host.h"

#ifdef USE_HOST

#include <gtest/gtest.h>

#include <string>

#include "esphome/components/logger/logger.h"
#include "esphome/core/application.h"

namespace esphome::uart::testing {

static size_t count_of(const std::string &text, const std::string &needle) {
  size_t count = 0;
  for (size_t pos = text.find(needle); pos != std::string::npos; pos = text.find(needle, pos + needle.size()))
    count++;
  return count;
}

// Calls available() at a loop start time of now_ms and returns what it logged.
static std::string log_available_at(HostUartComponent &uart, uint32_t now_ms, int passes) {
  LoopBlockingGuard dispatch{nullptr, nullptr, now_ms};
  // The test logger only prints while it has a baud rate.
  const uint32_t baud_rate = logger::global_logger->get_baud_rate();
  logger::global_logger->set_baud_rate(115200);
  ::testing::internal::CaptureStdout();
  for (int pass = 0; pass < passes; pass++)
    EXPECT_EQ(uart.available(), 0u);
  std::string log = ::testing::internal::GetCapturedStdout();
  logger::global_logger->set_baud_rate(baud_rate);
  return log;
}

// A port whose every ioctl fails, like a USB device that was unplugged while open.
TEST(HostUartPortError, FailingPortIsLoggedOncePerInterval) {
  HostUartComponent uart;
  uart.set_baud_rate(115200);
  uart.set_name("/dev/null");
  uart.setup();

  const std::string first = log_available_at(uart, 1000, 100);
  EXPECT_EQ(count_of(first, "Port /dev/null error"), 1u) << first;
  const std::string within = log_available_at(uart, 1000 + 59999, 1);
  EXPECT_EQ(count_of(within, "Port /dev/null error"), 0u) << within;
  const std::string after = log_available_at(uart, 1000 + 60000, 1);
  EXPECT_EQ(count_of(after, "Port /dev/null error"), 1u) << after;
}

}  // namespace esphome::uart::testing

#endif  // USE_HOST
