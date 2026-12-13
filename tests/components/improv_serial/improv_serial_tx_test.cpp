#ifdef USE_HOST
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <improv.h>

#include "esphome/components/improv_base/improv_base.h"
#include "esphome/components/logger/logger.h"
#include "esphome/components/network/util.h"
#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::improv_serial_cdc::logger {

struct FakeConsole {
  static constexpr size_t PACKET_SIZE = 64;
  std::span<const char> rx;
  std::string tx;
  size_t room{PACKET_SIZE};
  size_t stall_at{SIZE_MAX};

  bool console_read(uint8_t &byte) {
    if (this->rx.empty())
      return false;
    byte = this->rx.front();
    this->rx = this->rx.subspan(1);
    return true;
  }

  size_t console_write(const uint8_t *data, size_t len) {
    if (this->tx.size() == this->stall_at) {
      // Accept any subsequent write so a retry or a stray footer is visible in the capture.
      this->stall_at = SIZE_MAX;
      return 0;
    }
    // The CDC buffer is shared across writes until it fills or the write ends in a newline.
    const size_t count = std::min({len, this->room, this->stall_at - this->tx.size()});
    this->tx.append(data, data + count);
    this->room -= count;
    if (this->room == 0 || data[len - 1] == '\n')
      this->room = PACKET_SIZE;
    return count;
  }
};

static FakeConsole *global_logger;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

}  // namespace esphome::improv_serial_cdc::logger

// Build the real console path alongside the UART tests, with the host headers already loaded.
#define wifi improv_serial_wifi                         // NOLINT(cppcoreguidelines-macro-usage)
#include "external_components/wifi/wifi_component.cpp"  // NOLINT(bugprone-suspicious-include)
#undef USE_IMPROV_SERIAL_UART
#define USE_LOGGER_CONSOLE
#define USE_LOGGER_UART_SELECTION_USB_CDC
#define USE_ESP32
#define USE_WIFI
#define improv_serial improv_serial_cdc                                  // NOLINT(cppcoreguidelines-macro-usage)
#include "esphome/components/improv_serial/improv_serial_component.cpp"  // NOLINT(bugprone-suspicious-include)
#undef improv_serial
#undef wifi
#undef USE_ESP32

namespace esphome::improv_serial_cdc::testing {

std::string frame(improv::ImprovSerialType type, std::vector<uint8_t> data) {
  data.insert(data.begin(),
              {'I', 'M', 'P', 'R', 'O', 'V', improv::IMPROV_SERIAL_VERSION, type, static_cast<uint8_t>(data.size())});
  data.push_back(sum_bytes(data.data(), data.size()));
  data.push_back('\n');
  return {data.begin(), data.end()};
}

std::string reply(improv::Command command, const std::vector<std::string> &fields) {
  return frame(improv::TYPE_RPC_RESPONSE, improv::build_rpc_response(command, fields, false));
}

const auto SETTINGS = frame(improv::TYPE_RPC, {improv::WIFI_SETTINGS, 3, 1, 'a', 0});
const auto GET_STATE = frame(improv::TYPE_RPC, {improv::GET_CURRENT_STATE, 0});
const auto PROVISIONING = frame(improv::TYPE_CURRENT_STATE, {improv::STATE_PROVISIONING});
const auto PROVISIONED = frame(improv::TYPE_CURRENT_STATE, {improv::STATE_PROVISIONED});

class ImprovSerialTxTest : public ::testing::Test {
 protected:
  void SetUp() override {
    logger::global_logger = &this->console_;
    this->component_.setup();
  }
  void TearDown() override {
    global_improv_serial_component = nullptr;
    improv_serial_wifi::global_wifi_component = nullptr;
    logger::global_logger = nullptr;
  }

  const std::string &exchange_(const std::string &request, size_t stall_at = SIZE_MAX, int retries = 0) {
    this->console_.rx = request;
    this->console_.stall_at = stall_at;
    this->console_.tx.clear();  // Keep the remaining packet space across requests.
    LoopBlockingGuard guard{nullptr, nullptr, 1000};
    this->component_.loop();
    for (int i = 0; i < retries; ++i) {
      this->wifi_.loop();
      this->component_.loop();
    }
    EXPECT_TRUE(this->console_.rx.empty());
    EXPECT_EQ(this->console_.stall_at, SIZE_MAX);
    return this->console_.tx;
  }

  void check_stalls_(const std::string &request, const std::string &expected) {
    ASSERT_EQ(this->exchange_(request), expected);
    for (size_t stop = 0; stop < expected.size(); ++stop) {
      SCOPED_TRACE(stop);
      ASSERT_EQ(this->exchange_(request, stop), expected.substr(0, stop));
      ASSERT_EQ(this->exchange_(request), expected);
    }
  }

  improv_serial_wifi::WiFiComponent wifi_;
  ImprovSerialComponent component_;
  logger::FakeConsole console_;
};

TEST_F(ImprovSerialTxTest, CompletesShortWritesAcrossPacketBoundaries) {
  // A 49-byte URL fills one packet. The footer splits at 50 bytes and the payload at 52.
  for (size_t length : {19, 49, 50, 51, 52, 63, 192}) {
    SCOPED_TRACE(length);
    const std::string url(length, 'x');
    this->component_.set_next_url(url.c_str());
    EXPECT_EQ(this->exchange_(SETTINGS), PROVISIONING + PROVISIONED + reply(improv::WIFI_SETTINGS, {url}));
  }
}

TEST_F(ImprovSerialTxTest, KeepsProvisionedStateWhenTheReplyStalls) {
  const std::string url(63, 'x');
  this->component_.set_next_url(url.c_str());
  ASSERT_EQ(this->exchange_(SETTINGS, PROVISIONING.size()), PROVISIONING);
  this->check_stalls_(GET_STATE, PROVISIONED + reply(improv::GET_CURRENT_STATE, {url}));
}

TEST_F(ImprovSerialTxTest, ReturnsToAuthorizedWhenTheErrorFrameStalls) {
  // The stub fails to join BadNet on the third attempt.
  const auto bad_settings = frame(improv::TYPE_RPC, {improv::WIFI_SETTINGS, 8, 6, 'B', 'a', 'd', 'N', 'e', 't', 0});
  ASSERT_EQ(this->exchange_(bad_settings, PROVISIONING.size(), /*retries=*/2), PROVISIONING);
  EXPECT_EQ(this->exchange_(GET_STATE), frame(improv::TYPE_CURRENT_STATE, {improv::STATE_AUTHORIZED}));
}

TEST_F(ImprovSerialTxTest, DoesNotFinishAnInterruptedScan) {
  constexpr auto scan = improv::GET_WIFI_NETWORKS;
  this->check_stalls_(frame(improv::TYPE_RPC, {scan, 0}),
                      reply(scan, {"TestNet", "-50", "YES"}) + reply(scan, {"OpenNet", "-70", "NO"}) + reply(scan, {}));
}

}  // namespace esphome::improv_serial_cdc::testing
#endif  // USE_HOST
