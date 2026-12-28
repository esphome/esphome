#ifdef USE_HOST
#include <gtest/gtest.h>

#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "esphome/core/static_task.h"
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

// The test drives the microphone clock one block at a time.
#define USE_ESP32
// NOLINTBEGIN(readability-identifier-naming) - These stubs must match the FreeRTOS API.
static constexpr BaseType_t portNUM_PROCESSORS = 2;
static constexpr BaseType_t tskNO_AFFINITY = 0x7FFFFFFF;
static TickType_t xTaskGetTickCount() {
  static TickType_t ticks;
  return ticks++;
}
struct StaticQueue_t {};
static QueueHandle_t xQueueCreateStatic(UBaseType_t length, UBaseType_t item_size, uint8_t *, StaticQueue_t *) {
  return xQueueCreate(length, item_size);
}
static void vQueueDelete(QueueHandle_t queue) { delete queue; }
// NOLINTEND(readability-identifier-naming)
// The header skipped its body, because USE_ESP32 was not yet defined. The test needs no task.
namespace esphome {
class StaticTask {
 public:
  bool create(void (*)(void *), const char *, uint32_t, void *, unsigned, bool, BaseType_t) { return true; }
};
}  // namespace esphome
// NOLINTNEXTLINE(bugprone-suspicious-include): exercise production code with the host FreeRTOS double.
#include "esphome/components/loopback/loopback.cpp"

namespace esphome::loopback::testing {

class Output : public speaker::Speaker {
 public:
  void start() override { this->state_ = speaker::STATE_RUNNING; }
  void stop() override { this->state_ = speaker::STATE_STOPPED; }
  void finish() override { this->state_ = speaker::STATE_STOPPING; }
  void idle() { this->state_ = speaker::STATE_IDLE; }
  bool has_buffered_data() const override { return false; }
  size_t play(const uint8_t *data, size_t length) override {
    this->start();
    return length;
  }
  void played(uint32_t frames, int64_t end_us) { this->audio_output_callback_(frames, end_us); }
};

class TestSpeaker : public LoopbackSpeaker {
 public:
  using LoopbackSpeaker::LoopbackSpeaker;
  using LoopbackSpeaker::render_;
  ~TestSpeaker() { this->release_reference_(); }
};

TEST(Loopback, PreservesPendingFramesAcrossFormatChange) {
  Output output;
  LoopbackMicrophone mic(16000);
  TestSpeaker speaker(&output, &mic, 16000);
  speaker.setup();
  mic.start();
  const uint8_t mono[] = {1, 0};
  const uint8_t stereo[] = {0, 0, 2, 0, 0, 0, 4, 0};
  ASSERT_EQ(speaker.play(mono, sizeof(mono)), sizeof(mono));
  speaker.set_audio_stream_info({32, 2, 16000});
  EXPECT_EQ(speaker.play(stereo, sizeof(stereo)), 0u);
  EXPECT_EQ(output.get_audio_stream_info().get_channels(), 1);
  output.played(1, 10063);
  output.stop();
  ASSERT_EQ(speaker.play(stereo, sizeof(stereo)), sizeof(stereo));
  EXPECT_EQ(output.get_audio_stream_info(), speaker.get_audio_stream_info());
  output.played(1, 10125);
  int16_t samples[160];
  speaker.render_(samples, 10000);
  EXPECT_EQ(samples[0], 1);
  EXPECT_EQ(samples[1], 3);
}

TEST(Loopback, ExplicitStartChangesAnIdleOutputFormat) {
  Output output;
  LoopbackMicrophone mic(16000);
  TestSpeaker speaker(&output, &mic, 16000);
  speaker.start();
  output.idle();
  speaker.loop();
  speaker.set_audio_stream_info({16, 2, 16000});
  speaker.start();
  EXPECT_FALSE(output.is_running());
  output.stop();
  speaker.loop();
  EXPECT_TRUE(output.is_running());
  EXPECT_EQ(output.get_audio_stream_info(), speaker.get_audio_stream_info());
}

TEST(Loopback, StopCancelsDeferredStart) {
  Output output;
  LoopbackMicrophone mic(16000);
  TestSpeaker speaker(&output, &mic, 16000);
  speaker.start();
  speaker.set_audio_stream_info({16, 2, 16000});
  speaker.start();
  speaker.stop();
  speaker.loop();
  EXPECT_TRUE(output.is_stopped());
  speaker.start();
  EXPECT_TRUE(output.is_running());
  EXPECT_EQ(output.get_audio_stream_info(), speaker.get_audio_stream_info());
}

TEST(Loopback, FirstListenerReceivesOnlyTheCurrentBlock) {
  Output output;
  LoopbackMicrophone mic(16000);
  TestSpeaker speaker(&output, &mic, 16000);
  speaker.setup();
  const uint8_t data[] = {1, 0, 2, 0};
  ASSERT_EQ(speaker.play(data, sizeof(data)), sizeof(data));
  output.played(2, 20063);
  int16_t samples[160];
  speaker.render_(samples, 10000);
  EXPECT_EQ(samples[159], 0);
  mic.start();
  speaker.render_(samples, 20000);
  EXPECT_EQ(samples[0], 2);
}

}  // namespace esphome::loopback::testing
#endif
