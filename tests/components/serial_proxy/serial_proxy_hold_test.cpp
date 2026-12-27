#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "esphome/components/logger/logger.h"
#include "esphome/components/serial_proxy/serial_proxy.h"
#include "esphome/components/uart/uart_component.h"
#include "esphome/core/application.h"

namespace esphome::serial_proxy::testing {

namespace {

class MockUARTComponent : public uart::UARTComponent {
 public:
  std::vector<uint8_t> tx;
  std::vector<uint8_t> rx;
  // Bytes still to arrive, one after each successful read, as from a device that keeps sending
  size_t replenish_left{0};
  // Runs after each successful read, as a uart.debug automation would
  std::function<void()> on_read;

  void push_rx(size_t count, uint8_t byte) { this->rx.insert(this->rx.end(), count, byte); }

  void write_array(const uint8_t *data, size_t len) override { this->tx.insert(this->tx.end(), data, data + len); }
  bool read_array(uint8_t *data, size_t len) override {
    if (this->rx.size() < len)
      return false;
    std::copy(this->rx.begin(), this->rx.begin() + len, data);
    this->rx.erase(this->rx.begin(), this->rx.begin() + len);
    if (this->replenish_left > 0) {
      this->replenish_left--;
      this->rx.push_back(0xAA);
    }
    if (this->on_read)
      this->on_read();
    return true;
  }
  size_t available() override { return this->rx.size(); }
  MOCK_METHOD(bool, peek_byte, (uint8_t *data), (override));
  MOCK_METHOD(uart::UARTFlushResult, flush, (), (override));
  MOCK_METHOD(void, check_logger_conflict, (), (override));
#if defined(USE_ESP8266) || defined(USE_ESP32)
  void load_settings(bool dump_config) override {}
#endif
};

class TestTap : public SerialProxyTap {
 public:
  bool needs_port{true};
  size_t rx_calls{0};

  void on_device_rx(const uint8_t *data, size_t len) override { this->rx_calls++; }
  void on_client_tx(const uint8_t *data, size_t len) override {}
  bool tap_needs_port() const override { return this->needs_port; }
  void on_protocol_enabled() override {}
  void on_protocol_disabled() override {}
  void on_device_disconnected() override {}
};

// Only compared, never dereferenced on the paths tested here
api::APIConnection *const FAKE_CLIENT = reinterpret_cast<api::APIConnection *>(0x1);   // NOLINT
api::APIConnection *const OTHER_CLIENT = reinterpret_cast<api::APIConnection *>(0x2);  // NOLINT

class SerialProxyHoldTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->proxy_.set_uart_parent(&this->uart_);
    this->proxy_.call();  // setup(): holds are refused before it
  }
  void TearDown() override { App.scheduler.call(millis()); }

  MockUARTComponent uart_;
  SerialProxy proxy_;
};

}  // namespace

TEST_F(SerialProxyHoldTest, HoldIsTakenAndReleasedOnDestruction) {
  {
    auto hold = this->proxy_.try_hold("test");
    EXPECT_TRUE(hold);
    EXPECT_TRUE(this->proxy_.is_held());
    EXPECT_STREQ(this->proxy_.holder(), "test");
  }
  EXPECT_FALSE(this->proxy_.is_held());
  EXPECT_EQ(this->proxy_.holder(), nullptr);
}

TEST_F(SerialProxyHoldTest, SecondHoldIsRefused) {
  auto hold = this->proxy_.try_hold("test");
  ASSERT_TRUE(hold);
  EXPECT_FALSE(this->proxy_.try_hold("test"));
  EXPECT_FALSE(this->proxy_.try_hold("other"));
  EXPECT_STREQ(this->proxy_.holder(), "test");  // the refused requests left the hold alone
}

TEST_F(SerialProxyHoldTest, MovedFromHoldReleasesNothing) {
  auto first = this->proxy_.try_hold("test");
  {
    SerialProxyHold second = std::move(first);
    EXPECT_FALSE(first);  // NOLINT(bugprone-use-after-move,clang-analyzer-cplusplus.Move) - moved-from state
    first.release();      // NOLINT(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    EXPECT_TRUE(this->proxy_.is_held());
  }
  EXPECT_FALSE(this->proxy_.is_held());
}

TEST_F(SerialProxyHoldTest, MoveAssignReleasesTheOverwrittenHold) {
  SerialProxy other;
  other.set_uart_parent(&this->uart_);
  other.call();
  auto hold = this->proxy_.try_hold("x");
  hold = other.try_hold("y");
  EXPECT_FALSE(this->proxy_.is_held());
  EXPECT_TRUE(other.is_held());
}

TEST_F(SerialProxyHoldTest, SubscribeIsRefusedWhileHeld) {
  auto hold = this->proxy_.try_hold("test");
  EXPECT_EQ(this->proxy_.serial_proxy_request(FAKE_CLIENT, api::enums::SERIAL_PROXY_REQUEST_TYPE_SUBSCRIBE),
            SerialProxyResult::SERIAL_PROXY_RESULT_PORT_IN_USE);
  EXPECT_EQ(this->proxy_.get_api_connection(), nullptr);
}

TEST_F(SerialProxyHoldTest, SubscribeAfterReleaseSucceeds) {
  auto hold = this->proxy_.try_hold("test");
  this->proxy_.serial_proxy_request(FAKE_CLIENT, api::enums::SERIAL_PROXY_REQUEST_TYPE_SUBSCRIBE);
  hold.release();
  EXPECT_EQ(this->proxy_.serial_proxy_request(FAKE_CLIENT, api::enums::SERIAL_PROXY_REQUEST_TYPE_SUBSCRIBE),
            SerialProxyResult::SERIAL_PROXY_RESULT_OK);
  EXPECT_EQ(this->proxy_.get_api_connection(), FAKE_CLIENT);
}

TEST_F(SerialProxyHoldTest, ReleaseDrainsEveryWaitingByte) {
  auto hold = this->proxy_.try_hold("test");
  this->uart_.push_rx(300, 0x55);  // more than one SERIAL_PROXY_MAX_READ_SIZE chunk
  hold.release();
  EXPECT_EQ(this->uart_.available(), 0u);
}

TEST_F(SerialProxyHoldTest, ReleaseDrainsOnlyWhatWasWaiting) {
  auto hold = this->proxy_.try_hold("test");
  this->uart_.push_rx(300, 0x55);
  constexpr size_t replenish = 1000;  // finite, so a drain that chases new bytes still ends
  this->uart_.replenish_left = replenish;
  hold.release();
  // The 300 waiting bytes are gone; every byte that arrived during the drain is still queued
  EXPECT_EQ(std::count(this->uart_.rx.begin(), this->uart_.rx.end(), 0x55), 0);
  EXPECT_EQ(this->uart_.rx.size(), replenish - this->uart_.replenish_left);
  EXPECT_GT(this->uart_.rx.size(), 0u);
}

TEST_F(SerialProxyHoldTest, PortStaysHeldWhileReleaseDrains) {
  auto hold = this->proxy_.try_hold("test");
  this->uart_.push_rx(300, 0x55);  // more than one chunk, so a read runs before the last one
  size_t refused = 0;
  this->uart_.on_read = [this, &refused]() {
    auto other = this->proxy_.try_hold("other");
    refused += other ? 0 : 1;
  };
  hold.release();
  EXPECT_GT(refused, 0u);
  EXPECT_FALSE(this->proxy_.is_held());
}

TEST_F(SerialProxyHoldTest, TapIsNotObservedWhileHeld) {
  TestTap tap;
  this->proxy_.set_tap(&tap);
  ASSERT_TRUE(this->proxy_.tap_is_observed());
  auto hold = this->proxy_.try_hold("test");
  EXPECT_FALSE(this->proxy_.tap_is_observed());
  const uint8_t byte = 0x7E;
  EXPECT_FALSE(this->proxy_.write_from_tap(&byte, 1));
  EXPECT_TRUE(this->uart_.tx.empty());
}

TEST_F(SerialProxyHoldTest, TapPumpReadsNothingWhileHeld) {
  TestTap tap;
  this->proxy_.set_tap(&tap);
  auto hold = this->proxy_.try_hold("test");
  this->uart_.push_rx(10, 0x55);
  this->proxy_.tap_pump();
  EXPECT_EQ(tap.rx_calls, 0u);
  EXPECT_EQ(this->uart_.available(), 10u);
}

TEST_F(SerialProxyHoldTest, LoopLeavesThePortAloneWhileHeld) {
  TestTap tap;
  this->proxy_.set_tap(&tap);
  auto hold = this->proxy_.try_hold("test");
  this->proxy_.tap_request_port();  // a tap can wake the loop during a hold
  this->uart_.push_rx(10, 0x55);
  this->proxy_.loop();
  EXPECT_EQ(tap.rx_calls, 0u);
  EXPECT_EQ(this->uart_.available(), 10u);
  EXPECT_FALSE(this->proxy_.is_in_loop_state());
}

TEST_F(SerialProxyHoldTest, ReleaseResumesATapThatNeedsThePort) {
  TestTap tap;
  tap.needs_port = false;
  this->proxy_.set_tap(&tap);
  // The fixture's setup() found no subscriber and no tap wanting the port, so the loop stopped
  ASSERT_FALSE(this->proxy_.is_in_loop_state());
  tap.needs_port = true;
  auto hold = this->proxy_.try_hold("test");
  hold.release();
  EXPECT_TRUE(this->proxy_.is_in_loop_state());
  EXPECT_TRUE(this->proxy_.tap_is_observed());
}

TEST_F(SerialProxyHoldTest, HoldBeforeSetupIsRefused) {
  // setup() drives the modem lines; a holder must not be on the wire before it ran
  SerialProxy fresh;
  fresh.set_uart_parent(&this->uart_);
  auto hold = fresh.try_hold("test");
  EXPECT_FALSE(hold);
  EXPECT_FALSE(fresh.is_held());
  EXPECT_EQ(fresh.get_component_state() & COMPONENT_STATE_MASK, COMPONENT_STATE_CONSTRUCTION);
}

TEST_F(SerialProxyHoldTest, UnsubscribeBeforeSetupKeepsSetupPending) {
  // The API can already serve clients while an earlier component blocks setup
  SerialProxy fresh;
  fresh.set_uart_parent(&this->uart_);
  fresh.serial_proxy_request(FAKE_CLIENT, api::enums::SERIAL_PROXY_REQUEST_TYPE_SUBSCRIBE);
  fresh.serial_proxy_request(FAKE_CLIENT, api::enums::SERIAL_PROXY_REQUEST_TYPE_UNSUBSCRIBE);
  EXPECT_EQ(fresh.get_component_state() & COMPONENT_STATE_MASK, COMPONENT_STATE_CONSTRUCTION);
  EXPECT_FALSE(fresh.try_hold("test"));
  fresh.call();  // setup() still runs
  EXPECT_TRUE(fresh.try_hold("test"));
}

TEST_F(SerialProxyHoldTest, ClientSubscribedWhileSessionEndsKeepsTheLoop) {
  TestTap tap;
  tap.needs_port = false;  // only the subscriber can keep the loop running
  this->proxy_.set_tap(&tap);
  ASSERT_EQ(this->proxy_.serial_proxy_request(FAKE_CLIENT, api::enums::SERIAL_PROXY_REQUEST_TYPE_SUBSCRIBE),
            SerialProxyResult::SERIAL_PROXY_RESULT_OK);
  // A mode other than RAW makes the end of the session log
  ASSERT_EQ(this->proxy_.set_mode_from_client(FAKE_CLIENT, api::enums::SERIAL_PROXY_MODE_PROTOCOL),
            SerialProxyResult::SERIAL_PROXY_RESULT_OK);
  logger::Logger *previous = logger::global_logger;
  logger::Logger logger{0};
  logger.pre_setup();
  logger.set_log_level(ESPHOME_LOG_LEVEL_DEBUG);
  // A log callback subscribes the next client while the session ends
  logger.add_log_callback([this](uint8_t, const char *, const char *message, size_t len) {
    if (std::string(message, len).find("Session ended") != std::string::npos) {
      this->proxy_.serial_proxy_request(OTHER_CLIENT, api::enums::SERIAL_PROXY_REQUEST_TYPE_SUBSCRIBE);
    }
  });
  this->proxy_.serial_proxy_request(FAKE_CLIENT, api::enums::SERIAL_PROXY_REQUEST_TYPE_UNSUBSCRIBE);
  logger::global_logger = previous;
  EXPECT_EQ(this->proxy_.get_api_connection(), OTHER_CLIENT);
  EXPECT_TRUE(this->proxy_.is_in_loop_state());
}

}  // namespace esphome::serial_proxy::testing
