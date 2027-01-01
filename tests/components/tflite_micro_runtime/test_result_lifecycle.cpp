#ifdef USE_HOST
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
// Empty without USE_ESP32, and included first so the runtime does not pull in FreeRTOS.
#include "esphome/core/main_task.h"
#include "esphome/core/optional.h"
#include "esphome/core/string_ref.h"
#include "tflite_runtime_platform.h"

// Compile the production runtime; only the inference engine and the ESP platform headers use __sdk.
#define TFLITE_RUNTIME_TEST_DOUBLES
// A combined build links the real classes too, so the doubles get namespaces of their own.
#define tflite_memory_handler tflite_memory_handler_double
#define tflite_model_loader tflite_model_loader_double
#define tflite_output_processor tflite_output_processor_double
#define USE_ESP32
#ifndef USE_TFLITE_MICRO_HELPER
#define USE_TFLITE_MICRO_HELPER
#endif
#ifndef USE_TFLITE_MODEL_DEBUG
#define USE_TFLITE_MODEL_DEBUG
#endif
#ifndef USE_TFLITE_MODEL_COMPRESSION
#define USE_TFLITE_MODEL_COMPRESSION
#endif
#ifndef USE_TFLITE_MODEL_FILESYSTEM
#define USE_TFLITE_MODEL_FILESYSTEM
#endif
// NOLINTNEXTLINE(bugprone-suspicious-include): exercise the ESP-only runtime with the host doubles.
#include "esphome/components/tflite_micro_runtime/tflite_micro_runtime.cpp"

namespace esphome::tflite_micro_runtime::testing {

using tflite_runtime_testing::engine;

class Decoder : public tflite_output_processor::OutputDecoder {
 public:
  bool decode(TfLiteTensor *const *, size_t) override {
    ++this->calls;
    if (this->during_decode)
      this->during_decode();
    return this->succeeds;
  }
  unsigned calls{0};
  bool succeeds{true};
  std::function<void()> during_decode;
};

class Pipeline : public InputPipeline {
 public:
  bool fill(TfLiteTensor *, const uint8_t *, size_t) override {
    ++this->calls;
    return true;
  }
  const char *name() const override { return "test"; }
  unsigned calls{0};
};

class GeometryPipeline : public InputPipeline {
 public:
  bool fill(TfLiteTensor *, const uint8_t *, size_t) override {
    this->seen_width = this->width;
    this->seen_height = this->height;
    return this->succeeds;
  }
  void set_frame_geometry(int new_width, int new_height) override {
    this->width = new_width;
    this->height = new_height;
  }
  void get_frame_geometry(int *out_width, int *out_height) const override {
    *out_width = this->width;
    *out_height = this->height;
  }
  const char *name() const override { return "geometry"; }
  int width{3};
  int height{4};
  int seen_width{0};
  int seen_height{0};
  bool succeeds{true};
};

class ResultLifecycleTest : public ::testing::Test {
 protected:
  void SetUp() override {
    arch_init();  // this thread is the main loop
    engine = {};
    ASSERT_TRUE(this->helper.set_model(MODEL_DATA, sizeof(MODEL_DATA), 0));
    ASSERT_TRUE(this->helper.load_model());
  }
  void TearDown() override { arch_init(); }  // a test may have moved the main loop to another thread
  void subscribe() {
    this->helper.add_on_result_callback([this]() {
      ++this->notified;
      if (this->during_callback)
        this->during_callback();
    });
  }
  bool run() { return this->helper.run(this->input, sizeof(this->input)); }
  bool run_on_worker() {
    bool succeeded = false;
    std::thread worker([this, &succeeded]() { succeeded = this->run(); });
    worker.join();
    return succeeded;
  }

  static constexpr uint8_t MODEL_DATA[]{0};
  const uint8_t input[4]{};
  TFLiteMicroHelper helper;
  unsigned notified{0};
  std::function<void()> during_callback;
};

TEST_F(ResultLifecycleTest, AMainTaskRunDeliversExactlyOnce) {
  this->subscribe();
  ASSERT_TRUE(this->run());
  EXPECT_EQ(this->notified, 1u);
  this->helper.loop();
  EXPECT_EQ(this->notified, 1u);
}

TEST_F(ResultLifecycleTest, ARunDuringBootDeliversAtOnce) {
  std::thread([]() { arch_init(); }).join();  // the platform does not know the main task yet
  this->subscribe();
  ASSERT_TRUE(this->run());
  EXPECT_EQ(this->notified, 1u);
  EXPECT_TRUE(this->run());
  EXPECT_EQ(this->notified, 2u);
}

TEST_F(ResultLifecycleTest, AResultThatCannotBeProcessedFailsTheRun) {
  this->subscribe();
  ASSERT_TRUE(this->run());
  engine.processing_succeeds = false;
  EXPECT_FALSE(this->run());
  EXPECT_FALSE(this->helper.get_last_result().valid);
  EXPECT_EQ(this->notified, 1u);
  engine.processing_succeeds = true;
  ASSERT_TRUE(this->run());
  engine.processing_succeeds = false;
  EXPECT_FALSE(this->helper.run_inference(this->input, sizeof(this->input)).has_value());
  EXPECT_FALSE(this->helper.get_last_result().valid);
  EXPECT_EQ(this->notified, 2u);
}

TEST_F(ResultLifecycleTest, AWorkerResultWaitsForTheMainLoopAndKeepsItsTensors) {
  this->subscribe();
  ASSERT_TRUE(this->run_on_worker());
  EXPECT_EQ(this->notified, 0u);
  EXPECT_FALSE(this->run_on_worker());
  EXPECT_EQ(this->helper.invoke(), kTfLiteError);
  EXPECT_FALSE(this->helper.run_inference_on_buffer(this->input, sizeof(this->input)));
  EXPECT_FALSE(this->helper.unload_model());
  EXPECT_EQ(engine.invocations, 1u);

  this->helper.loop();
  EXPECT_EQ(this->notified, 1u);
  this->helper.loop();
  EXPECT_EQ(this->notified, 1u);
  EXPECT_TRUE(this->run_on_worker());
  this->helper.loop();
  EXPECT_EQ(this->notified, 2u);
  EXPECT_TRUE(this->helper.unload_model());
}

TEST_F(ResultLifecycleTest, ACallbackCannotStartAnotherRunOrUnload) {
  this->subscribe();
  this->during_callback = [this]() {
    EXPECT_FALSE(this->run());
    EXPECT_FALSE(this->helper.run_inference(this->input, sizeof(this->input)).has_value());
    EXPECT_EQ(this->helper.invoke(), kTfLiteError);
    EXPECT_FALSE(this->helper.unload_model());
    EXPECT_EQ(this->helper.get_last_result().value, 1.0f);
  };
  ASSERT_TRUE(this->helper.run_inference(this->input, sizeof(this->input)).has_value());
  EXPECT_EQ(this->notified, 1u);
  EXPECT_EQ(engine.invocations, 1u);
}

TEST_F(ResultLifecycleTest, AFailedRunReleasesTheReservation) {
  this->subscribe();
  engine.invoke_status = kTfLiteError;
  EXPECT_FALSE(this->run());
  EXPECT_FALSE(this->helper.run_inference(this->input, sizeof(this->input)).has_value());
  EXPECT_EQ(this->notified, 0u);
  engine.invoke_status = kTfLiteOk;
  EXPECT_TRUE(this->run());
  EXPECT_EQ(this->notified, 1u);
}

TEST_F(ResultLifecycleTest, ADecoderFailureReleasesTheReservation) {
  Decoder decoder;
  this->helper.set_output_decoder(&decoder);
  this->subscribe();
  decoder.succeeds = false;
  EXPECT_FALSE(this->run());
  EXPECT_EQ(this->notified, 0u);
  decoder.succeeds = true;
  EXPECT_TRUE(this->run());
  EXPECT_EQ(this->notified, 1u);
}

TEST_F(ResultLifecycleTest, ANullPayloadNeverReachesThePipeline) {
  Pipeline pipeline;
  this->helper.set_input_pipeline(&pipeline);
  this->subscribe();
  EXPECT_FALSE(this->helper.run(nullptr, sizeof(this->input)));
  EXPECT_EQ(pipeline.calls, 0u);
  EXPECT_EQ(this->notified, 0u);
  EXPECT_TRUE(this->run());
  EXPECT_EQ(pipeline.calls, 1u);
}

TEST_F(ResultLifecycleTest, ASameTaskReentryIsRejectedInsteadOfDeadlocking) {
  Decoder decoder;
  this->helper.set_output_decoder(&decoder);
  decoder.during_decode = [this]() {
    EXPECT_EQ(this->helper.get_arena_used_bytes(), 0u);
    EXPECT_FALSE(this->run());
  };
  EXPECT_TRUE(this->run());
  EXPECT_EQ(decoder.calls, 1u);
  EXPECT_EQ(this->helper.get_arena_used_bytes(), 128u);
}

TEST_F(ResultLifecycleTest, AnInvocationHoldsTheSharedLockAndRefusesANestedOne) {
  TFLiteMicroHelper other;
  ASSERT_TRUE(other.set_model(MODEL_DATA, sizeof(MODEL_DATA), 0));
  ASSERT_TRUE(other.load_model());
  engine.during_invoke = [&other]() {
    engine.during_invoke = nullptr;
    EXPECT_TRUE(tflite_invoke_lock::InvokeLock::held_by_current_task());
    EXPECT_EQ(other.invoke(), kTfLiteError);
  };
  EXPECT_EQ(this->helper.invoke(), kTfLiteOk);
  EXPECT_EQ(engine.invocations, 1u);
  EXPECT_FALSE(tflite_invoke_lock::InvokeLock::held_by_current_task());
  EXPECT_EQ(other.invoke(), kTfLiteOk);
}

TEST_F(ResultLifecycleTest, ARawRunStoresItsResultWithoutASubscriber) {
  ASSERT_TRUE(this->run());
  EXPECT_TRUE(this->helper.get_last_result().valid);
  EXPECT_EQ(this->helper.get_last_result().value, 1.0f);
}

TEST_F(ResultLifecycleTest, AComponentThatFailedToBootRefusesNotifiedRuns) {
  TFLiteMicroHelper failed;
  ASSERT_TRUE(failed.set_model(MODEL_DATA, sizeof(MODEL_DATA), 0));
  engine.load_succeeds = false;
  failed.setup();
  ASSERT_TRUE(failed.is_failed());
  engine.load_succeeds = true;
  ASSERT_TRUE(failed.load_model());
  EXPECT_TRUE(failed.run(this->input, sizeof(this->input)));  // nothing to deliver
  failed.add_on_result_callback([]() {});
  EXPECT_FALSE(failed.run(this->input, sizeof(this->input)));
  EXPECT_FALSE(failed.run_inference(this->input, sizeof(this->input)).has_value());
  EXPECT_TRUE(failed.unload_model());
}

TEST_F(ResultLifecycleTest, ASetupAfterAFailedOneClearsTheFailure) {
  TFLiteMicroHelper recovering;
  ASSERT_TRUE(recovering.set_model(MODEL_DATA, sizeof(MODEL_DATA), 0));
  engine.load_succeeds = false;
  recovering.setup();
  ASSERT_TRUE(recovering.is_failed());
  engine.load_succeeds = true;
  recovering.reset_to_construction_state();
  recovering.setup();
  ASSERT_FALSE(recovering.is_failed());
  recovering.add_on_result_callback([]() {});
  EXPECT_TRUE(recovering.run(this->input, sizeof(this->input)));
}

TEST_F(ResultLifecycleTest, AFrameSizeAppliesToOneRunAndIsRestoredAfterIt) {
  GeometryPipeline pipeline;
  this->helper.set_input_pipeline(&pipeline);
  ASSERT_TRUE(this->helper.run(this->input, sizeof(this->input), 10, 20));
  EXPECT_EQ(pipeline.seen_width, 10);
  EXPECT_EQ(pipeline.seen_height, 20);
  EXPECT_EQ(pipeline.width, 3);
  EXPECT_EQ(pipeline.height, 4);
  ASSERT_TRUE(this->run());
  EXPECT_EQ(pipeline.seen_width, 3);
  EXPECT_EQ(pipeline.seen_height, 4);
}

TEST_F(ResultLifecycleTest, AFrameSizeIsRestoredAfterAFailedRun) {
  GeometryPipeline pipeline;
  pipeline.succeeds = false;
  this->helper.set_input_pipeline(&pipeline);
  EXPECT_FALSE(this->helper.run(this->input, sizeof(this->input), 10, 20));
  EXPECT_EQ(pipeline.seen_width, 10);
  EXPECT_EQ(pipeline.width, 3);
  EXPECT_EQ(pipeline.height, 4);
}

TEST_F(ResultLifecycleTest, TheMainTaskIsToldWhenTheArenaSizeCannotBeSet) {
  std::atomic<bool> held{false};
  std::atomic<bool> release{false};
  std::thread worker([&]() {
    InferenceSession session(&this->helper);
    held = true;
    while (!release)
      std::this_thread::yield();
  });
  while (!held)
    std::this_thread::yield();
  EXPECT_FALSE(this->helper.set_tensor_arena_size(1024));
  release = true;
  worker.join();
  EXPECT_TRUE(this->helper.set_tensor_arena_size(1024));
}

TEST_F(ResultLifecycleTest, AParameterSweepHoldsTheSharedLock) {
  bool held = false;
  engine.during_invoke = [&held]() { held = tflite_invoke_lock::InvokeLock::held_by_current_task(); };
  this->helper.debug_test_parameters({});
  EXPECT_TRUE(held);
  EXPECT_FALSE(tflite_invoke_lock::InvokeLock::held_by_current_task());
}

TEST_F(ResultLifecycleTest, ADecoderRunDropsTheResultOfAnEarlierRun) {
  Decoder decoder;
  this->helper.set_output_decoder(&decoder);
  this->subscribe();
  ASSERT_TRUE(this->helper.run_inference(this->input, sizeof(this->input)).has_value());
  EXPECT_TRUE(this->helper.get_last_result().valid);
  this->during_callback = [this]() { EXPECT_FALSE(this->helper.get_last_result().valid); };
  ASSERT_TRUE(this->run());
  EXPECT_EQ(this->notified, 2u);
}

TEST_F(ResultLifecycleTest, AnUnmappedOutputTypeIsNotifiedWithAnInvalidResult) {
  this->subscribe();
  ASSERT_TRUE(this->run());
  engine.output_type = kTfLiteInt32;
  const auto result = this->helper.run_inference(this->input, sizeof(this->input));
  ASSERT_TRUE(result.has_value());
  EXPECT_FALSE(result->valid);
  EXPECT_FALSE(this->helper.get_last_result().valid);
  ASSERT_TRUE(this->run());
  EXPECT_FALSE(this->helper.get_last_result().valid);
  EXPECT_EQ(this->notified, 3u);
}

TEST_F(ResultLifecycleTest, AFailedLoadReleasesTheArenaAndCanBeRetried) {
  ASSERT_TRUE(this->helper.unload_model());
  engine.load_succeeds = false;
  const unsigned unloads = engine.unloads;
  EXPECT_FALSE(this->helper.load_model());
  EXPECT_FALSE(this->helper.is_model_loaded());
  EXPECT_EQ(engine.unloads, unloads + 1);
  EXPECT_EQ(this->helper.get_tensor_arena_size_actual(), 0u);
  EXPECT_FALSE(this->helper.get_last_load_stats().success);
  EXPECT_FALSE(this->run());
  engine.load_succeeds = true;
  EXPECT_TRUE(this->helper.load_model());
  EXPECT_TRUE(this->run());
}

TEST_F(ResultLifecycleTest, AFailedArenaAllocationFailsTheLoad) {
  ASSERT_TRUE(this->helper.unload_model());
  engine.allocation_succeeds = false;
  EXPECT_FALSE(this->helper.load_model());
  EXPECT_FALSE(this->helper.is_model_loaded());
  engine.allocation_succeeds = true;
  EXPECT_TRUE(this->helper.load_model());
}

TEST_F(ResultLifecycleTest, AReloadAfterUnloadRunsAgain) {
  ASSERT_TRUE(this->run());
  EXPECT_FALSE(this->helper.load_model());  // already loaded
  ASSERT_TRUE(this->helper.unload_model());
  EXPECT_EQ(this->helper.input_tensor(), nullptr);
  EXPECT_FALSE(this->run());
  ASSERT_TRUE(this->helper.load_model());
  EXPECT_TRUE(this->run());
  EXPECT_EQ(engine.invocations, 2u);
}

TEST_F(ResultLifecycleTest, ACompressedModelIsHeldOnlyWhileItIsLoaded) {
  TFLiteMicroHelper packed;
  ASSERT_TRUE(packed.set_compressed_model(MODEL_DATA, sizeof(MODEL_DATA), 8, 1));
  EXPECT_EQ(engine.inflated_copies, 0u);
  for (int round = 0; round < 2; round++) {
    ASSERT_TRUE(packed.load_model());
    EXPECT_EQ(engine.inflated_copies, 1u);
    EXPECT_TRUE(packed.run(this->input, sizeof(this->input)));
    EXPECT_FALSE(packed.set_compressed_model(MODEL_DATA, sizeof(MODEL_DATA), 8, 1));
    ASSERT_TRUE(packed.unload_model());
    EXPECT_EQ(engine.inflated_copies, 0u);
  }
  EXPECT_EQ(packed.get_model_size_bytes(), 8u);
}

TEST_F(ResultLifecycleTest, EveryFailedLoadFreesTheInflatedCopy) {
  TFLiteMicroHelper packed;
  ASSERT_TRUE(packed.set_compressed_model(MODEL_DATA, sizeof(MODEL_DATA), 8, 1));
  for (bool *step :
       {&engine.inflate_succeeds, &engine.crc_succeeds, &engine.allocation_succeeds, &engine.load_succeeds}) {
    *step = false;
    EXPECT_FALSE(packed.load_model());
    EXPECT_EQ(engine.inflated_copies, 0u);
    *step = true;
  }
  EXPECT_TRUE(packed.load_model());
  EXPECT_EQ(engine.inflated_copies, 1u);
}

TEST_F(ResultLifecycleTest, ADeferredSetupChecksACompressedModelAndFreesIt) {
  TFLiteMicroHelper packed;
  ASSERT_TRUE(packed.set_compressed_model(MODEL_DATA, sizeof(MODEL_DATA), 8, 1));
  packed.set_defer_load(true);
  packed.setup();
  EXPECT_FALSE(packed.is_failed());
  EXPECT_FALSE(packed.is_model_loaded());
  EXPECT_EQ(engine.inflated_copies, 0u);

  TFLiteMicroHelper broken;
  ASSERT_TRUE(broken.set_compressed_model(MODEL_DATA, sizeof(MODEL_DATA), 8, 1));
  broken.set_defer_load(true);
  engine.crc_succeeds = false;
  broken.setup();
  EXPECT_TRUE(broken.is_failed());
  EXPECT_EQ(engine.inflated_copies, 0u);
}

TEST_F(ResultLifecycleTest, AModelFileIsHeldOnlyWhileItIsLoaded) {
  TFLiteMicroHelper stored;
  ASSERT_TRUE(stored.set_model_file("/sd/model.tflite", 8, 1));
  EXPECT_EQ(engine.file_copies, 0u);
  for (int round = 0; round < 2; round++) {
    ASSERT_TRUE(stored.load_model());
    EXPECT_EQ(engine.file_copies, 1u);
    EXPECT_TRUE(stored.run(this->input, sizeof(this->input)));
    EXPECT_FALSE(stored.set_model_file("/sd/other.tflite", 8, 1));  // loaded
    ASSERT_TRUE(stored.unload_model());
    EXPECT_EQ(engine.file_copies, 0u);
  }
  EXPECT_EQ(stored.get_model_size_bytes(), 8u);
}

TEST_F(ResultLifecycleTest, EveryFailedLoadFreesTheModelFile) {
  TFLiteMicroHelper stored;
  ASSERT_TRUE(stored.set_model_file("/sd/model.tflite", 8, 1));
  for (bool *step :
       {&engine.file_read_succeeds, &engine.crc_succeeds, &engine.allocation_succeeds, &engine.load_succeeds}) {
    *step = false;
    EXPECT_FALSE(stored.load_model());
    EXPECT_EQ(engine.file_copies, 0u);
    *step = true;
  }
  EXPECT_TRUE(stored.load_model());
  EXPECT_EQ(engine.file_copies, 1u);
}

TEST_F(ResultLifecycleTest, ADeferredSetupChecksAModelFileAndFreesIt) {
  const std::string path = ::testing::TempDir() + "tflite_present.tflite";
  std::ofstream(path) << "model";
  TFLiteMicroHelper stored;
  ASSERT_TRUE(stored.set_model_file(path.c_str(), 8, 1));
  EXPECT_LT(stored.get_setup_priority(), TFLiteMicroHelper().get_setup_priority());  // after the mounts
  stored.set_defer_load(true);
  stored.setup();
  EXPECT_FALSE(stored.is_failed());
  EXPECT_FALSE(stored.is_model_loaded());
  EXPECT_EQ(engine.file_copies, 0u);

  TFLiteMicroHelper missing;
  ASSERT_TRUE(missing.set_model_file(path.c_str(), 8, 1));
  missing.set_defer_load(true);
  engine.file_read_succeeds = false;
  missing.setup();
  EXPECT_TRUE(missing.is_failed());
  EXPECT_EQ(engine.file_copies, 0u);
}

TEST_F(ResultLifecycleTest, TheBootWaitsForAModelFileThatIsNotThereYet) {
  const std::string path = ::testing::TempDir() + "tflite_late.tflite";
  std::remove(path.c_str());
  TFLiteMicroHelper stored;
  ASSERT_TRUE(stored.set_model_file(path.c_str(), 8, 1));
  stored.setup();
  EXPECT_FALSE(stored.can_proceed());
  EXPECT_FALSE(stored.is_failed());
  std::ofstream(path) << "model";
  EXPECT_TRUE(stored.can_proceed());
  EXPECT_TRUE(stored.is_model_loaded());
  std::remove(path.c_str());
}

TEST_F(ResultLifecycleTest, AReplacedSourceEndsTheWaitForTheModelFile) {
  const std::string path = ::testing::TempDir() + "tflite_never.tflite";
  std::remove(path.c_str());
  TFLiteMicroHelper stored;
  ASSERT_TRUE(stored.set_model_file(path.c_str(), 8, 1));
  stored.setup();
  EXPECT_FALSE(stored.can_proceed());
  ASSERT_TRUE(stored.set_model(MODEL_DATA, sizeof(MODEL_DATA), 0));
  EXPECT_TRUE(stored.can_proceed());
  EXPECT_TRUE(stored.is_model_loaded());
}

TEST_F(ResultLifecycleTest, SetupLeavesAnAlreadyLoadedModelAlone) {
  for (bool deferred : {false, true}) {
    TFLiteMicroHelper packed;
    ASSERT_TRUE(packed.set_compressed_model(MODEL_DATA, sizeof(MODEL_DATA), 8, 1));
    ASSERT_TRUE(packed.load_model());
    packed.set_defer_load(deferred);
    packed.setup();
    EXPECT_FALSE(packed.is_failed());
    EXPECT_TRUE(packed.is_model_loaded());
    EXPECT_EQ(engine.inflated_copies, 1u);
  }
}

TEST_F(ResultLifecycleTest, AnInvocationDropsTheStoredResult) {
  ASSERT_TRUE(this->run());
  ASSERT_TRUE(this->helper.get_last_result().valid);
  ASSERT_EQ(this->helper.invoke(), kTfLiteOk);
  EXPECT_FALSE(this->helper.get_last_result().valid);
}

TEST_F(ResultLifecycleTest, ASourceReplacesTheModelFile) {
  TFLiteMicroHelper stored;
  ASSERT_TRUE(stored.set_model_file("/sd/model.tflite", 8, 1));
  ASSERT_TRUE(stored.set_model(MODEL_DATA, sizeof(MODEL_DATA), 0));
  ASSERT_TRUE(stored.load_model());
  EXPECT_EQ(engine.file_copies, 0u);  // the flash model is used, nothing is read
}

TEST_F(ResultLifecycleTest, AnUnloadWaitsForAnInferenceSession) {
  std::atomic<bool> unloaded{false};
  std::thread worker;
  {
    InferenceSession session(&this->helper);
    ASSERT_TRUE(session.valid());
    worker = std::thread([this, &unloaded]() {
      this->helper.unload_model();
      unloaded = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_FALSE(unloaded);
    EXPECT_EQ(session.invoke(), kTfLiteOk);
    EXPECT_NE(session.output_tensor(), nullptr);
  }
  worker.join();
  EXPECT_TRUE(unloaded);
  EXPECT_FALSE(this->helper.is_model_loaded());
}

TEST_F(ResultLifecycleTest, TheMainTaskDoesNotWaitForAFileModelThatIsNotLoaded) {
  TFLiteMicroHelper stored;
  ASSERT_TRUE(stored.set_model_file("/sd/model.tflite", 8, 1));
  std::atomic<bool> held{false};
  std::atomic<bool> release{false};
  // Stands for a task that holds the lock while it reads the model file.
  std::thread worker([&]() {
    InferenceSession session(&stored);
    held = true;
    while (!release)
      std::this_thread::yield();
  });
  while (!held)
    std::this_thread::yield();
  EXPECT_FALSE(stored.load_model());  // returns instead of waiting
  release = true;
  worker.join();
  EXPECT_TRUE(stored.load_model());
}

TEST_F(ResultLifecycleTest, TheMainTaskGettersDoNotWaitForABusyModel) {
  ASSERT_TRUE(this->run());
  ASSERT_TRUE(this->helper.get_last_result().valid);
  std::atomic<bool> held{false};
  std::atomic<bool> release{false};
  // Stands for a worker inside an inference session or a parameter sweep.
  std::thread worker([&]() {
    InferenceSession session(&this->helper);
    held = true;
    while (!release)
      std::this_thread::yield();
  });
  while (!held)
    std::this_thread::yield();
  EXPECT_FALSE(this->helper.get_last_result().valid);  // returns instead of waiting
  EXPECT_EQ(this->helper.get_input_width(), 0);
  EXPECT_EQ(this->helper.get_model_size_bytes(), 0u);
  EXPECT_EQ(this->helper.get_arena_used_bytes(), 0u);
  EXPECT_EQ(this->helper.get_model_spec().input_width, 0);
  EXPECT_EQ(this->helper.input_tensor(), nullptr);
  release = true;
  worker.join();
  EXPECT_TRUE(this->helper.get_last_result().valid);
  EXPECT_GT(this->helper.get_model_size_bytes(), 0u);
}

TEST_F(ResultLifecycleTest, ACallbackReadsItsResultWhileAnotherTaskHoldsTheLock) {
  std::atomic<bool> held{false};
  std::atomic<bool> release{false};
  // Stands for a worker that is reading the arena statistics, with the lock held, as the result is delivered.
  engine.during_arena_query = [&]() {
    held = true;
    while (!release)
      std::this_thread::yield();
  };
  std::thread worker;
  bool valid = false;
  bool has_output = false;
  this->helper.add_on_result_callback([&]() {
    worker = std::thread([&]() { this->helper.get_arena_used_bytes(); });
    while (!held)
      std::this_thread::yield();
    valid = this->helper.get_last_result().valid;
    has_output = this->helper.output_tensor() != nullptr;
    release = true;
  });
  ASSERT_TRUE(this->run());
  worker.join();
  EXPECT_TRUE(valid);
  EXPECT_TRUE(has_output);
}

TEST_F(ResultLifecycleTest, TheMainTaskDoesNotWaitToLoadOrUnloadForABusyModel) {
  std::atomic<bool> held{false};
  std::atomic<bool> release{false};
  std::thread worker([&]() {
    InferenceSession session(&this->helper);
    held = true;
    while (!release)
      std::this_thread::yield();
  });
  while (!held)
    std::this_thread::yield();
  EXPECT_FALSE(this->helper.unload_model());  // returns instead of waiting
  EXPECT_FALSE(this->helper.load_model());
  release = true;
  worker.join();
  EXPECT_TRUE(this->helper.is_model_loaded());
}

TEST_F(ResultLifecycleTest, TheMainTaskDoesNotWaitForAnotherTasksInvocation) {
  std::atomic<bool> held{false};
  std::atomic<bool> release{false};
  // Stands for a worker inside another model's invoke() or a parameter sweep.
  std::thread worker([&]() {
    tflite_invoke_lock::InvokeLock lock;
    held = true;
    while (!release)
      std::this_thread::yield();
  });
  while (!held)
    std::this_thread::yield();
  EXPECT_EQ(this->helper.invoke(), kTfLiteError);  // returns instead of waiting
  release = true;
  worker.join();
  EXPECT_EQ(this->helper.invoke(), kTfLiteOk);
}

TEST_F(ResultLifecycleTest, SetupIsTriedAgainWhileAnotherTaskHoldsTheModel) {
  for (bool deferred : {false, true}) {
    TFLiteMicroHelper busy;
    ASSERT_TRUE(busy.set_model(MODEL_DATA, sizeof(MODEL_DATA), 0));
    busy.set_defer_load(deferred);
    std::atomic<bool> held{false};
    std::atomic<bool> release{false};
    std::thread worker([&]() {
      InferenceSession session(&busy);
      held = true;
      while (!release)
        std::this_thread::yield();
    });
    while (!held)
      std::this_thread::yield();
    busy.setup();
    EXPECT_FALSE(busy.can_proceed());
    EXPECT_FALSE(busy.is_failed());
    release = true;
    worker.join();
    EXPECT_TRUE(busy.can_proceed());
    EXPECT_FALSE(busy.is_failed());
    EXPECT_EQ(busy.is_model_loaded(), !deferred);
  }
}

}  // namespace esphome::tflite_micro_runtime::testing
#endif
