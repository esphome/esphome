#ifdef USE_HOST
#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <span>
#include <thread>
#include <vector>
#include "esphome/components/http_request/http_request.h"
#include "esphome/core/application.h"
#include "esphome/core/base_automation.h"
#include "esphome/core/log.h"

// Compile the production component; only the task, the download and the engine use __sdk.
#define TFLITE_HTTP_RUNTIME_TEST_DOUBLES
// A combined build links the real classes too, so the doubles get names of their own.
#define StaticTask HttpRuntimeTestStaticTask
#define TfLiteTensor HttpRuntimeTestTfLiteTensor
#define tflite_micro_runtime http_runtime_test_micro_runtime
#define tflite_model_loader http_runtime_test_model_loader
#define tflite_output_processor http_runtime_test_output_processor
#ifndef USE_TFLITE_MICRO_HELPER
#define USE_TFLITE_MICRO_HELPER
#endif
#ifndef USE_TFLITE_MODEL_DOWNLOAD
#define USE_TFLITE_MODEL_DOWNLOAD
#endif
// NOLINTNEXTLINE(bugprone-suspicious-include): exercise the ESP-only component with the host doubles.
#include "esphome/components/tflite_http_runtime/tflite_http_runtime.cpp"

namespace esphome::tflite_http_runtime::testing {

using tflite_http_runtime_testing::create_succeeds;
using tflite_http_runtime_testing::engine;

class Listener final : public ModelListener {
 public:
  explicit Listener(TFLiteHttpRuntime *runtime) : runtime_(runtime) {}

  std::span<const uint8_t> get_model_input() override {
    EXPECT_EQ(this->runtime_->get_model_spec().input_width, 32);
    if (this->outputs.size() == this->inputs)
      return {};
    this->input_ = this->outputs.size();
    return {&this->input_, 1};
  }
  bool on_model_result() override {
    EXPECT_EQ(this->runtime_->output_count(), 1u);
    EXPECT_EQ(this->runtime_->output_tensor(1), nullptr);
    this->outputs.push_back(this->runtime_->output_tensor(0)->value);
    return this->outputs.size() < this->inputs;
  }
  void on_model_end(bool succeeded) override {
    this->ends++;
    this->succeeded = succeeded;
    EXPECT_FALSE(this->runtime_->is_running());
    EXPECT_EQ(this->runtime_->output_count(), 0u);
    EXPECT_EQ(engine.models, 0u);
    EXPECT_EQ(engine.arenas, 0u);
    if (this->on_end)
      this->on_end();
  }

  size_t inputs{1};
  std::vector<int> outputs;
  unsigned ends{0};
  bool succeeded{false};
  std::function<void()> on_end;

 protected:
  TFLiteHttpRuntime *runtime_;
  uint8_t input_{0};
};

class TFLiteHttpRuntimeTest : public ::testing::Test {
 protected:
  void SetUp() override {
    engine.hold_download = false;
    engine.download_succeeds = true;
    engine.load_succeeds = true;
    engine.unload_succeeds = true;
    engine.failing_inference = 0;
    engine.downloads = 0;
    create_succeeds = true;
  }

  void loop_until_idle_() {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (this->runtime_.is_running()) {
      this->runtime_.loop();
      std::this_thread::yield();
      if (std::chrono::steady_clock::now() > deadline) {
        engine.hold_download = false;
        FAIL() << "the run did not end";
      }
    }
  }

  /// Run the listener and expect a failure that leaves nothing allocated.
  void expect_failure_(size_t results) {
    Listener listener(&this->runtime_);
    listener.inputs = 3;
    ASSERT_TRUE(this->runtime_.run(&listener));
    this->loop_until_idle_();
    EXPECT_EQ(listener.ends, 1u);
    EXPECT_FALSE(listener.succeeded);
    EXPECT_EQ(listener.outputs.size(), results);
  }

  TFLiteHttpRuntime runtime_{nullptr, "https://example.invalid/model.tflite", 0, 1024};
};

TEST_F(TFLiteHttpRuntimeTest, OneDownloadServesEveryInput) {
  Listener listener(&this->runtime_);
  listener.inputs = 5;
  unsigned results = 0;
  this->runtime_.add_on_result_callback([&results]() { results++; });
  ASSERT_TRUE(this->runtime_.run(&listener));
  EXPECT_FALSE(this->runtime_.run(&listener));
  this->loop_until_idle_();
  EXPECT_TRUE(listener.succeeded);
  EXPECT_EQ(listener.ends, 1u);
  EXPECT_EQ(listener.outputs, (std::vector<int>{1, 2, 3, 4, 5}));
  EXPECT_EQ(results, 5u);
  EXPECT_EQ(engine.downloads, 1u);
}

TEST_F(TFLiteHttpRuntimeTest, EveryFailureFreesTheMemory) {
  engine.download_succeeds = false;
  this->expect_failure_(0);
  engine.download_succeeds = true;
  engine.load_succeeds = false;
  this->expect_failure_(0);
  engine.load_succeeds = true;
  engine.failing_inference = 2;
  this->expect_failure_(1);
}

TEST_F(TFLiteHttpRuntimeTest, FailedUnloadIsRetriedWithAWarning) {
  Listener listener(&this->runtime_);
  engine.unload_succeeds = false;
  ASSERT_TRUE(this->runtime_.run(&listener));
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!this->runtime_.status_has_warning()) {
    this->runtime_.loop();
    std::this_thread::yield();
    ASSERT_LT(std::chrono::steady_clock::now(), deadline);
  }
  // Still failing: the run is not over and the model is still loaded
  this->runtime_.loop();
  EXPECT_TRUE(this->runtime_.is_running());
  EXPECT_EQ(listener.ends, 0u);
  EXPECT_EQ(engine.arenas, 1u);
  engine.unload_succeeds = true;
  this->loop_until_idle_();
  EXPECT_FALSE(this->runtime_.status_has_warning());
  EXPECT_EQ(listener.ends, 1u);
  EXPECT_TRUE(listener.succeeded);
}

TEST_F(TFLiteHttpRuntimeTest, NoInputEndsTheRun) {
  Listener listener(&this->runtime_);
  listener.inputs = 0;
  ASSERT_TRUE(this->runtime_.run(&listener));
  this->loop_until_idle_();
  EXPECT_EQ(listener.ends, 1u);
  EXPECT_FALSE(listener.succeeded);
}

TEST_F(TFLiteHttpRuntimeTest, RunThatCannotStartDoesNotCallTheListener) {
  Listener listener(&this->runtime_);
  create_succeeds = false;
  EXPECT_FALSE(this->runtime_.run(&listener));
  EXPECT_FALSE(this->runtime_.is_running());
  EXPECT_EQ(listener.ends, 0u);
  create_succeeds = true;
  ASSERT_TRUE(this->runtime_.run(&listener));
  this->loop_until_idle_();
  EXPECT_TRUE(listener.succeeded);
}

TEST_F(TFLiteHttpRuntimeTest, TheEndOfARunCanStartTheNextOne) {
  Listener next(&this->runtime_);
  Listener listener(&this->runtime_);
  listener.on_end = [this, &next]() { EXPECT_TRUE(this->runtime_.run(&next)); };
  ASSERT_TRUE(this->runtime_.run(&listener));
  this->loop_until_idle_();
  EXPECT_TRUE(listener.succeeded);
  EXPECT_TRUE(next.succeeded);
  EXPECT_EQ(engine.downloads, 2u);
}

/// Counted by the actions; templatable values only take lambdas without captures.
struct Calls {
  int inputs;
  int errors;
  int next;
  int inputs_before_next;
};
static Calls calls;

class RunActionTest : public TFLiteHttpRuntimeTest {
 protected:
  void SetUp() override {
    TFLiteHttpRuntimeTest::SetUp();
    calls = {};
    this->action_.set_data([](int x) -> std::span<const uint8_t> {
      static const uint8_t INPUT = 1;
      EXPECT_EQ(x, 9);
      calls.inputs++;
      return {&INPUT, 1};
    });
    this->action_.add_on_error({&this->error_});
    this->automation_.add_actions({&this->action_, &this->next_});
  }

  std::function<void()> on_error_;
  RunAction<int> action_{&this->runtime_};
  LambdaAction<int> error_{[this](int) {
    calls.errors++;
    if (this->on_error_)
      this->on_error_();
  }};
  LambdaAction<int> next_{[](int) {
    calls.next++;
    calls.inputs_before_next = calls.inputs;
  }};
  Trigger<int> trigger_;
  Automation<int> automation_{&this->trigger_};
};

TEST_F(RunActionTest, NextActionWaitsForTheEndOfTheRun) {
  this->trigger_.trigger(9);
  EXPECT_EQ(calls.next, 0);
  this->loop_until_idle_();
  EXPECT_EQ(calls.inputs, 1);
  EXPECT_EQ(calls.errors, 0);
  EXPECT_EQ(calls.next, 1);
}

TEST_F(RunActionTest, NextActionFollowsAFailedRun) {
  engine.download_succeeds = false;
  this->trigger_.trigger(9);
  this->loop_until_idle_();
  EXPECT_EQ(calls.errors, 1);
  EXPECT_EQ(calls.next, 1);
}

TEST_F(RunActionTest, StopDuringTheDownloadAsksForNoInput) {
  engine.hold_download = true;
  this->trigger_.trigger(9);
  this->automation_.stop();
  engine.hold_download = false;
  this->loop_until_idle_();
  EXPECT_EQ(calls.inputs, 0);
  EXPECT_EQ(calls.errors, 0);
  EXPECT_EQ(calls.next, 0);
  // The action works again afterwards
  this->trigger_.trigger(9);
  this->loop_until_idle_();
  EXPECT_EQ(calls.next, 1);
}

TEST_F(RunActionTest, RestartDuringTheRunStartsAgainAfterIt) {
  engine.hold_download = true;
  this->trigger_.trigger(9);
  this->automation_.stop();
  this->trigger_.trigger(9);
  EXPECT_EQ(calls.errors, 0);
  engine.hold_download = false;
  this->loop_until_idle_();
  EXPECT_EQ(engine.downloads, 2u);
  EXPECT_EQ(calls.inputs, 1);
  EXPECT_EQ(calls.errors, 0);
  EXPECT_EQ(calls.next, 1);
}

TEST_F(RunActionTest, StopDropsAQueuedRestart) {
  engine.hold_download = true;
  this->trigger_.trigger(9);
  this->automation_.stop();
  this->trigger_.trigger(9);
  this->automation_.stop();
  engine.hold_download = false;
  this->loop_until_idle_();
  EXPECT_EQ(engine.downloads, 1u);
  EXPECT_EQ(calls.next, 0);
}

TEST_F(RunActionTest, StopFromOnErrorDropsTheRest) {
  engine.download_succeeds = false;
  this->on_error_ = [this]() { this->automation_.stop(); };
  this->trigger_.trigger(9);
  this->loop_until_idle_();
  EXPECT_EQ(calls.errors, 1);
  EXPECT_EQ(calls.next, 0);
}

TEST_F(RunActionTest, RestartFromOnErrorContinuesOnlyTheNewRun) {
  engine.download_succeeds = false;
  this->on_error_ = [this]() {
    engine.download_succeeds = true;
    this->automation_.stop();
    this->trigger_.trigger(9);
    EXPECT_EQ(calls.next, 0);
  };
  this->trigger_.trigger(9);
  this->loop_until_idle_();
  EXPECT_EQ(calls.errors, 1);
  EXPECT_EQ(calls.inputs, 1);
  EXPECT_EQ(calls.next, 1);
  EXPECT_EQ(calls.inputs_before_next, 1);
}

TEST_F(RunActionTest, RestartAfterAFailedStartContinuesOnlyTheNewRun) {
  create_succeeds = false;
  this->on_error_ = [this]() {
    create_succeeds = true;
    this->automation_.stop();
    this->trigger_.trigger(9);
  };
  this->trigger_.trigger(9);
  EXPECT_EQ(calls.next, 0);
  this->loop_until_idle_();
  EXPECT_EQ(calls.errors, 1);
  EXPECT_EQ(calls.next, 1);
}

}  // namespace esphome::tflite_http_runtime::testing
#endif  // USE_HOST
