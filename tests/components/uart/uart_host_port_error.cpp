#include "esphome/components/uart/uart_component_host.h"

#ifdef USE_HOST

#include <gtest/gtest.h>

#include <string>

#include "esphome/components/logger/logger.h"

namespace esphome::uart::testing {

static size_t count_of(const std::string &text, const std::string &needle) {
  size_t count = 0;
  for (size_t pos = text.find(needle); pos != std::string::npos; pos = text.find(needle, pos + needle.size()))
    count++;
  return count;
}

// A port whose every ioctl fails, like a USB device that was unplugged while open.
TEST(HostUartPortError, FailingPortIsLoggedOncePerInterval) {
  HostUartComponent uart;
  uart.set_baud_rate(115200);
  uart.set_name("/dev/null");
  uart.setup();

  // The test logger only prints while it has a baud rate.
  const uint32_t baud_rate = logger::global_logger->get_baud_rate();
  logger::global_logger->set_baud_rate(115200);
  ::testing::internal::CaptureStdout();
  for (int pass = 0; pass < 100; pass++)
    EXPECT_EQ(uart.available(), 0u);
  const std::string log = ::testing::internal::GetCapturedStdout();
  logger::global_logger->set_baud_rate(baud_rate);

  EXPECT_EQ(count_of(log, "Port /dev/null error"), 1u) << log;
}

}  // namespace esphome::uart::testing

#endif  // USE_HOST
