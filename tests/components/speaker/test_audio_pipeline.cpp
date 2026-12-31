#ifdef USE_HOST
#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

// Compile the production pipeline in this translation unit against the shared FreeRTOS doubles.
#define USE_ESP32
#define USE_SPEAKER
// Avoid ODR conflicts with other host test translation units that define their own StaticTask or RingBuffer.
#define StaticTask AudioPipelineTestStaticTask
#define RingBuffer AudioPipelineTestRingBuffer
#include "esphome/components/audio/audio_decoder.h"
#include "esphome/components/audio/audio_reader.h"
#include "esphome/components/ring_buffer/ring_buffer.h"
#include "esphome/components/speaker/media_player/audio_pipeline.h"

namespace esphome {

bool StaticTask::create(TaskFunction_t, const char *, uint32_t, void *, UBaseType_t, bool, BaseType_t) {
  this->handle_ = reinterpret_cast<TaskHandle_t>(this);
  return true;
}
bool StaticTask::destroy() {
  this->handle_ = nullptr;
  return true;
}
bool StaticTask::deallocate() {
  this->handle_ = nullptr;
  return true;
}

namespace ring_buffer {
RingBuffer::~RingBuffer() {}
std::unique_ptr<RingBuffer> RingBuffer::create(size_t, uint8_t, MemoryPreference) { return nullptr; }
size_t RingBuffer::available() const { return 0; }
}  // namespace ring_buffer

namespace audio {
AudioTransferBuffer::~AudioTransferBuffer() {}
void AudioTransferBuffer::clear_buffered_data() {}
bool AudioTransferBuffer::has_buffered_data() const { return false; }
void AudioSinkTransferBuffer::clear_buffered_data() {}
bool AudioSinkTransferBuffer::has_buffered_data() const { return false; }
AudioReader::~AudioReader() {}
esp_err_t AudioReader::add_sink(const std::weak_ptr<ring_buffer::RingBuffer> &) { return ESP_OK; }
esp_err_t AudioReader::start(const AudioFile *, AudioFileType &) { return ESP_OK; }
esp_err_t AudioReader::start(const std::string &, AudioFileType &) { return ESP_OK; }
AudioReaderState AudioReader::read() { return AudioReaderState::FINISHED; }

AudioDecoder::AudioDecoder(size_t, size_t) {}
esp_err_t AudioDecoder::add_source(std::weak_ptr<ring_buffer::RingBuffer> &) { return ESP_OK; }
esp_err_t AudioDecoder::add_sink(speaker::Speaker *) { return ESP_OK; }
esp_err_t AudioDecoder::start(AudioFileType) { return ESP_OK; }
AudioDecoderState AudioDecoder::decode(bool) { return AudioDecoderState::FINISHED; }
}  // namespace audio

}  // namespace esphome

// NOLINTNEXTLINE(bugprone-suspicious-include): exercise production code with the host FreeRTOS doubles.
#include "esphome/components/speaker/media_player/audio_pipeline.cpp"

#undef StaticTask
#undef RingBuffer

namespace esphome::speaker {

struct AudioPipelineTestAccess {
  static bool take_reader_command(AudioPipeline &pipeline, EventBits_t event_bits) {
    return pipeline.take_reader_command_(event_bits);
  }
};

}  // namespace esphome::speaker

namespace esphome::speaker::testing {

namespace {

class FakeSpeaker : public Speaker {
 public:
  size_t play(const uint8_t *, size_t length) override { return length; }
  void start() override { this->state_ = STATE_RUNNING; }
  void stop() override {
    this->stop_calls++;
    this->state_ = STATE_STOPPED;
  }
  void finish() override {
    this->finish_calls++;
    this->state_ = STATE_STOPPED;
  }
  bool has_buffered_data() const override { return false; }

  int stop_calls{0};
  int finish_calls{0};
};

static constexpr EventBits_t FINISHED_BITS =
    EventGroupBits::READER_MESSAGE_FINISHED | EventGroupBits::DECODER_MESSAGE_FINISHED;

void start_url(AudioPipeline &pipeline) { pipeline.start_url("second"); }
void start_file(AudioPipeline &pipeline) {
  static const audio::AudioFile FILE{};
  pipeline.start_file(&FILE);
}

}  // namespace

class AudioPipelineTest : public ::testing::Test {
 protected:
  // Plays a first request to the end, leaving both workers idle with their finished bits set.
  void finish_first_playback() {
    this->pipeline.start_url("first");
    ASSERT_EQ(this->pipeline.process_state(), AudioPipelineState::PLAYING);
    ASSERT_NE(event_group_test::last_created, nullptr);
    event_group_test::last_created->bits = FINISHED_BITS;
    ASSERT_EQ(this->pipeline.process_state(), AudioPipelineState::STOPPED);
    // A second pass deletes the old tasks and calls finish() on the speaker.
    ASSERT_EQ(this->pipeline.process_state(), AudioPipelineState::STOPPED);
  }

  FakeSpeaker speaker;
  AudioPipeline pipeline{&this->speaker, 1024, false, "test", 1};
};

class StaleFinishedBitsTest : public AudioPipelineTest,
                              public ::testing::WithParamInterface<void (*)(AudioPipeline &)> {};

TEST_P(StaleFinishedBitsTest, DoNotStopNextRequest) {
  this->finish_first_playback();

  GetParam()(this->pipeline);
  EXPECT_EQ(this->pipeline.process_state(), AudioPipelineState::PLAYING);
  // The reader has not taken the init command yet, so the finished bits from the first run must not end this one.
  EXPECT_EQ(this->pipeline.process_state(), AudioPipelineState::PLAYING);
  EXPECT_EQ(this->speaker.finish_calls, 1);
}

INSTANTIATE_TEST_SUITE_P(AudioPipeline, StaleFinishedBitsTest, ::testing::Values(&start_url, &start_file));

TEST_F(AudioPipelineTest, ReaderTakesInitCommandWhenStopIsAlsoSet) {
  this->pipeline.start_url("first");
  ASSERT_EQ(this->pipeline.process_state(), AudioPipelineState::PLAYING);
  ASSERT_NE(event_group_test::last_created, nullptr);
  auto *group = event_group_test::last_created;

  // The reader wakes with both init and stop set, as when a stop arrives right after queueing media.
  group->bits |= EventGroupBits::PIPELINE_COMMAND_STOP;
  EXPECT_FALSE(AudioPipelineTestAccess::take_reader_command(this->pipeline, group->bits));
  EXPECT_FALSE(group->bits & (EventGroupBits::READER_COMMAND_INIT_FILE | EventGroupBits::READER_COMMAND_INIT_HTTP));
  EXPECT_FALSE(group->bits & EventGroupBits::READER_MESSAGE_FINISHED);

  // The reader loops back to its idle wait with both finished bits set.
  group->bits |= FINISHED_BITS;
  // The stop completes without opening media.
  EXPECT_EQ(this->pipeline.process_state(), AudioPipelineState::STOPPED);
  // The next pass deletes the old tasks.
  EXPECT_EQ(this->pipeline.process_state(), AudioPipelineState::STOPPED);

  // A later request can still start.
  this->pipeline.start_url("next");
  EXPECT_EQ(this->pipeline.process_state(), AudioPipelineState::PLAYING);
  EXPECT_TRUE(group->bits & EventGroupBits::READER_COMMAND_INIT_HTTP);
  EXPECT_FALSE(group->bits & EventGroupBits::PIPELINE_COMMAND_STOP);
}

TEST_F(AudioPipelineTest, ReplacingActivePlaybackWaitsForTheDecoder) {
  this->pipeline.start_url("first");
  ASSERT_EQ(this->pipeline.process_state(), AudioPipelineState::PLAYING);
  ASSERT_NE(event_group_test::last_created, nullptr);
  auto *group = event_group_test::last_created;

  // The reader reached the end and is idle while the decoder is still playing.
  group->bits = EventGroupBits::READER_MESSAGE_FINISHED;

  this->pipeline.start_url("second");
  EXPECT_TRUE(group->bits & EventGroupBits::PIPELINE_COMMAND_STOP);
  // The decoder has not acknowledged the stop yet, so the replacement must wait.
  EXPECT_EQ(this->pipeline.process_state(), AudioPipelineState::PLAYING);

  // The decoder finishes after seeing the stop command.
  group->bits |= EventGroupBits::DECODER_MESSAGE_FINISHED;
  EXPECT_EQ(this->pipeline.process_state(), AudioPipelineState::STOPPED);

  // The next pass sends the replacement to the idle workers.
  EXPECT_EQ(this->pipeline.process_state(), AudioPipelineState::PLAYING);
  EXPECT_FALSE(group->bits & EventGroupBits::PIPELINE_COMMAND_STOP);
  EXPECT_TRUE(group->bits & EventGroupBits::READER_COMMAND_INIT_HTTP);
  // Both finished bits are still set from the idle workers, but the init command is waiting.
  EXPECT_EQ(this->pipeline.process_state(), AudioPipelineState::PLAYING);
}

}  // namespace esphome::speaker::testing
#endif  // USE_HOST
