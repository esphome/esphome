#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "esphome/components/emontx/emontx.h"
#include "../common.h"

namespace esphome::emontx::testing {

namespace {
class EmonTxVersionCallbackTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sut_.set_uart_parent(&this->uart_);
    this->sut_.add_on_version_callback(
        [this](StringRef version) { this->seen_.emplace_back(version.c_str(), version.size()); });
  }

  void TearDown() override { cancel_timers(&this->sut_); }

  // Lets the delayed 'v' go out
  static void run_timers() { testing::run_timers(300); }

  std::string tx_() const { return std::string(this->uart_.tx.begin(), this->uart_.tx.end()); }

  MockUARTComponent uart_;
  EmonTx sut_;
  std::vector<std::string> seen_;
};
}  // namespace

TEST_F(EmonTxVersionCallbackTest, VersionLineReachesCallback) {
  this->uart_.push_rx("> Firmware:\r\n  - Bootloader: UART (.bin)\r\n  - Version:    v1.1.1\r\n");
  this->sut_.loop();
  ASSERT_EQ(this->seen_.size(), 1u);
  EXPECT_EQ(this->seen_[0], "v1.1.1");
}

TEST_F(EmonTxVersionCallbackTest, TrailingSpacesAreNotPartOfTheVersion) {
  this->uart_.push_rx("  - Version:    v1.2.0  \r\n");
  this->sut_.loop();
  ASSERT_EQ(this->seen_.size(), 1u);
  EXPECT_EQ(this->seen_[0], "v1.2.0");
}

TEST_F(EmonTxVersionCallbackTest, SetupRequestsVersionWithoutTextSensor) {
  this->sut_.setup();
  run_timers();
  EXPECT_EQ(this->tx_(), "\nv\n");
}

}  // namespace esphome::emontx::testing
