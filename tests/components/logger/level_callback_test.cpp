#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/logger/logger.h"
#include "esphome/core/log.h"

namespace esphome::logger::testing {

struct LevelRecorder : LoggerLevelListener {
  void on_log_level_change(uint8_t level) override { this->levels.push_back(level); }
  std::vector<uint8_t> levels;
};

class LevelCallbackTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->previous_ = global_logger;
    this->logger_.pre_setup();
  }
  void TearDown() override { global_logger = this->previous_; }

  Logger *previous_{nullptr};
  Logger logger_{0};
};

TEST_F(LevelCallbackTest, LambdaAndDeprecatedListenerBothSeeLevelChanges) {
  std::vector<uint8_t> levels;
  this->logger_.add_level_callback([&levels](uint8_t level) { levels.push_back(level); });
  LevelRecorder listener;
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
  this->logger_.add_level_listener(&listener);
#pragma GCC diagnostic pop

  this->logger_.set_log_level(ESPHOME_LOG_LEVEL_WARN);
  this->logger_.set_log_level(ESPHOME_LOG_LEVEL_DEBUG);

  const std::vector<uint8_t> expected{ESPHOME_LOG_LEVEL_WARN, ESPHOME_LOG_LEVEL_DEBUG};
  EXPECT_EQ(levels, expected);
  EXPECT_EQ(listener.levels, expected);
}

}  // namespace esphome::logger::testing
