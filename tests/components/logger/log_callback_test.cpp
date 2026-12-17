#include <gtest/gtest.h>

#include <string>
#include <type_traits>
#include <vector>

#include "esphome/components/logger/logger.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::logger::testing {

static constexpr const char *const TAG = "cb.test";
using LogFn = Callback<void(uint8_t, const char *, const char *, size_t)>;

static void on_message(const uint8_t & /*level*/, const char *const & /*tag*/, const char *const & /*message*/) {}
static_assert(LogFn::fits_inline<OnMessageForwarder<ESPHOME_LOG_LEVEL_WARN, on_message>>());

class LogCallbackTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->previous_ = global_logger;
    this->logger_.pre_setup();
    this->logger_.set_log_level(ESPHOME_LOG_LEVEL_DEBUG);
  }
  void TearDown() override { global_logger = this->previous_; }

 public:
  // Public so the deprecated form's captureless function can reach them through the instance pointer
  std::vector<std::string> lambda_lines_;
  std::vector<std::string> instance_lines_;

 protected:
  Logger *previous_{nullptr};
  Logger logger_{0};
};

TEST_F(LogCallbackTest, LambdaAndDeprecatedInstanceFormBothReceiveLines) {
  auto cb = [this](uint8_t, const char *, const char *message, size_t len) {
    this->lambda_lines_.emplace_back(message, len);
  };
  static_assert(LogFn::fits_inline<decltype(cb)>());
  this->logger_.add_log_callback(cb);
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
  this->logger_.add_log_callback(this, [](void *self, uint8_t, const char *, const char *message, size_t len) {
    static_cast<LogCallbackTest *>(self)->instance_lines_.emplace_back(message, len);
  });
#pragma GCC diagnostic pop

  ESP_LOGI(TAG, "hello");

  ASSERT_EQ(this->lambda_lines_.size(), 1u);
  ASSERT_EQ(this->instance_lines_.size(), 1u);
  EXPECT_NE(this->lambda_lines_[0].find("hello"), std::string::npos);
  EXPECT_EQ(this->lambda_lines_[0], this->instance_lines_[0]);
}

// Empty but not const-callable, so it is stored on the heap and must keep its instance word
struct MutableCounter {
  void operator()(uint8_t, const char *, const char *, size_t) {
    mutable_counter_calls++;
    last_self = this;
  }
  static inline int mutable_counter_calls = 0;
  static inline const MutableCounter *last_self = nullptr;
};
static_assert(std::is_empty_v<MutableCounter> && !LogFn::fits_inline<MutableCounter>());

TEST_F(LogCallbackTest, EmptyCallableOnTheHeapStillRuns) {
  MutableCounter::mutable_counter_calls = 0;
  MutableCounter::last_self = nullptr;
  this->logger_.add_log_callback(MutableCounter{});

  ESP_LOGI(TAG, "hello");

  EXPECT_EQ(MutableCounter::mutable_counter_calls, 1);
  EXPECT_NE(MutableCounter::last_self, nullptr);
}

}  // namespace esphome::logger::testing
