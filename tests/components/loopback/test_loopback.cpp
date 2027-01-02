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
  ~TestSpeaker() { this->release_reference_(); }
  void render(int16_t (&samples)[160], int64_t start_us) {
    int32_t sum[160];
    uint16_t peak[160];
    this->render_block_(samples, sum, peak, 160, start_us);
  }
  void fail() { this->status_set_error(); }
  int decimate(int16_t *samples, int count) const { return this->decimate_(samples, count); }
};

class LoopbackTest : public ::testing::Test {
 protected:
  Output output_;
  LoopbackMicrophone mic_{16000};
  TestSpeaker speaker_{&output_, &mic_, 16000};
};

TEST_F(LoopbackTest, PreservesPendingFramesAcrossFormatChange) {
  this->speaker_.setup();
  this->mic_.start();
  const uint8_t mono[] = {1, 0};
  const uint8_t stereo[] = {0, 0, 2, 0, 0, 0, 4, 0};
  ASSERT_EQ(this->speaker_.play(mono, sizeof(mono)), sizeof(mono));
  this->speaker_.set_audio_stream_info({32, 2, 16000});
  EXPECT_EQ(this->speaker_.play(stereo, sizeof(stereo)), 0u);
  EXPECT_EQ(this->output_.get_audio_stream_info().get_channels(), 1);
  this->output_.played(1, 10063);
  this->output_.stop();
  ASSERT_EQ(this->speaker_.play(stereo, sizeof(stereo)), sizeof(stereo));
  EXPECT_EQ(this->output_.get_audio_stream_info(), this->speaker_.get_audio_stream_info());
  this->output_.played(1, 10125);
  int16_t samples[160];
  this->speaker_.render(samples, 10000);
  EXPECT_EQ(samples[0], 1);
  EXPECT_EQ(samples[1], 3);
}

TEST_F(LoopbackTest, ExplicitStartChangesAnIdleOutputFormat) {
  this->speaker_.start();
  this->output_.idle();
  this->speaker_.loop();
  this->speaker_.set_audio_stream_info({16, 2, 16000});
  this->speaker_.start();
  EXPECT_FALSE(this->output_.is_running());
  this->output_.stop();
  this->speaker_.loop();
  EXPECT_TRUE(this->output_.is_running());
  EXPECT_EQ(this->output_.get_audio_stream_info(), this->speaker_.get_audio_stream_info());
}

TEST_F(LoopbackTest, StopCancelsDeferredStart) {
  this->speaker_.start();
  this->speaker_.set_audio_stream_info({16, 2, 16000});
  this->speaker_.start();
  this->speaker_.stop();
  this->speaker_.loop();
  EXPECT_TRUE(this->output_.is_stopped());
  this->speaker_.start();
  EXPECT_TRUE(this->output_.is_running());
  EXPECT_EQ(this->output_.get_audio_stream_info(), this->speaker_.get_audio_stream_info());
}

TEST_F(LoopbackTest, FirstListenerReceivesOnlyTheCurrentBlock) {
  this->speaker_.setup();
  const uint8_t data[] = {1, 0, 2, 0};
  ASSERT_EQ(this->speaker_.play(data, sizeof(data)), sizeof(data));
  this->output_.played(2, 20063);
  int16_t samples[160];
  this->speaker_.render(samples, 10000);
  EXPECT_EQ(samples[159], 0);
  this->mic_.start();
  this->speaker_.render(samples, 20000);
  EXPECT_EQ(samples[0], 2);
}

TEST_F(LoopbackTest, DecimationAveragesGroupsOfFrames) {
  int16_t samples[6] = {3, 6, 9, -3, -6, -9};
  EXPECT_EQ(this->speaker_.decimate(samples, 6), 6);
  this->speaker_.set_decimation(3);
  ASSERT_EQ(this->speaker_.decimate(samples, 6), 2);
  EXPECT_EQ(samples[0], 6);
  EXPECT_EQ(samples[1], -6);
}

// Plays one 16-bit mono frame on a loopback and reports it as played in the first microphone block.
static void play_frame(TestSpeaker &speaker, Output &output, int16_t value) {
  const uint8_t data[] = {static_cast<uint8_t>(value & 0xFF), static_cast<uint8_t>((value >> 8) & 0xFF)};
  ASSERT_EQ(speaker.play(data, sizeof(data)), sizeof(data));
  output.played(1, 10063);
}

class MergedLoopbackTest : public LoopbackTest {
 protected:
  MergedLoopbackTest() { this->speaker_.add_merged(&this->merged_); }
  Output merged_output_;
  TestSpeaker merged_{&merged_output_, nullptr, 16000};
};

TEST_F(MergedLoopbackTest, RendersIntoTheTargetMicrophone) {
  this->speaker_.setup();
  this->merged_.setup();
  this->mic_.start();
  play_frame(this->merged_, this->merged_output_, 5);
  int16_t samples[160];
  this->speaker_.render(samples, 10000);
  EXPECT_EQ(samples[0], 5);
}

TEST_F(MergedLoopbackTest, RendersSilenceBeforeSetup) {
  this->speaker_.setup();
  this->mic_.start();
  int16_t samples[160];
  samples[0] = 1;
  this->speaker_.render(samples, 10000);
  EXPECT_EQ(samples[0], 0);
}

TEST_F(MergedLoopbackTest, ClampsOnceInAnyOrder) {
  Output second_output;
  TestSpeaker second{&second_output, nullptr, 16000};
  this->speaker_.add_merged(&second);
  this->speaker_.setup();
  this->merged_.setup();
  second.setup();
  this->mic_.start();
  play_frame(this->speaker_, this->output_, 30000);
  play_frame(this->merged_, this->merged_output_, 30000);
  play_frame(second, second_output, -30000);
  int16_t samples[160];
  this->speaker_.render(samples, 10000);
  EXPECT_EQ(samples[0], 30000);
}

TEST_F(MergedLoopbackTest, IsWeightedByItsVolume) {
  this->speaker_.setup();
  this->merged_.setup();
  this->merged_output_.set_volume(0.5f);
  this->merged_.loop();
  this->speaker_.loop();
  this->mic_.start();
  play_frame(this->speaker_, this->output_, 1000);
  play_frame(this->merged_, this->merged_output_, -2000);
  int16_t samples[160];
  this->speaker_.render(samples, 10000);
  // Volume 0.5 plays at -24.5 dB, like the I2S speaker: 1000 - 2000 * 244 / 4096.
  EXPECT_EQ(samples[0], 880);
}

TEST_F(MergedLoopbackTest, QuietOutputLosesLevelOnlyWhereALouderOnePlays) {
  this->speaker_.setup();
  this->merged_.setup();
  this->merged_output_.set_volume(0.5f);
  this->merged_.loop();
  this->speaker_.loop();
  this->mic_.start();
  const uint8_t quiet[] = {0xE8, 0x03, 0xE8, 0x03};
  ASSERT_EQ(this->merged_.play(quiet, sizeof(quiet)), sizeof(quiet));
  this->merged_output_.played(2, 10125);
  const uint8_t loud[] = {0, 0};
  ASSERT_EQ(this->speaker_.play(loud, sizeof(loud)), sizeof(loud));
  this->output_.played(1, 10125);
  int16_t samples[160];
  this->speaker_.render(samples, 10000);
  EXPECT_EQ(samples[0], 1000);
  EXPECT_EQ(samples[1], 1000 * 244 / 4096);
}

TEST_F(LoopbackTest, AdjacentEventsSharingAFrameAddItOnce) {
  this->speaker_.setup();
  this->mic_.start();
  const uint8_t data[] = {0x20, 0x4E, 0x20, 0x4E, 0x20, 0x4E};
  ASSERT_EQ(this->speaker_.play(data, sizeof(data)), sizeof(data));
  // Both events end on rounded timestamps, so the first one's last frame is also the second one's first.
  this->output_.played(2, 10125);
  this->output_.played(1, 10125);
  int16_t samples[160];
  this->speaker_.render(samples, 10000);
  EXPECT_EQ(samples[1], 20000);
}

TEST_F(LoopbackTest, QuietVolumeKeepsAReference) {
  this->speaker_.setup();
  this->output_.set_volume(0.0015f);
  this->speaker_.loop();
  this->mic_.start();
  play_frame(this->speaker_, this->output_, 1000);
  int16_t samples[160];
  this->speaker_.render(samples, 10000);
  EXPECT_EQ(samples[0], 1000);
}

TEST_F(MergedLoopbackTest, StopsWhenItsTargetFailed) {
  this->speaker_.fail();
  this->merged_.setup();
  this->mic_.start();
  play_frame(this->merged_, this->merged_output_, 5);
  int16_t samples[160];
  this->speaker_.render(samples, 10000);
  EXPECT_EQ(samples[0], 0);
}

}  // namespace esphome::loopback::testing
#endif
