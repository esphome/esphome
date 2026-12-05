#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "esphome/components/logger/logger.h"
#include "esphome/core/component.h"

namespace esphome::logger::testing {

// Python declares both as a PollingComponent; only the second is one in C++
class NotAPoller : public Component {};
class RealPoller : public PollingComponent {
 public:
  RealPoller() : PollingComponent(1000) {}
  void update() override {}
};

class DeclaredPollerLogTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->previous_ = global_logger;
    this->logger_.pre_setup();
    this->logger_.set_log_level(ESPHOME_LOG_LEVEL_DEBUG);
    this->logger_.add_log_callback(&this->lines_, capture);
  }
  void TearDown() override { global_logger = this->previous_; }

  static void capture(void *lines, uint8_t level, const char *tag, const char *message, size_t len) {
    static_cast<std::vector<std::string> *>(lines)->emplace_back(message, len);
  }

  Logger *previous_{nullptr};
  Logger logger_{0};
  std::vector<std::string> lines_;
};

TEST_F(DeclaredPollerLogTest, MismatchIsLoggedAsError) {
  NotAPoller component;
  check_declared_poller(&component);
  ASSERT_EQ(this->lines_.size(), 1u);
  EXPECT_NE(this->lines_[0].find("[E][component"), std::string::npos) << this->lines_[0];
  EXPECT_NE(this->lines_[0].find("is declared as a PollingComponent in Python but is not one in C++"),
            std::string::npos)
      << this->lines_[0];
}

TEST_F(DeclaredPollerLogTest, RealPollerLogsNothing) {
  RealPoller poller;
  check_declared_poller(&poller);
  EXPECT_TRUE(this->lines_.empty());
}

}  // namespace esphome::logger::testing
