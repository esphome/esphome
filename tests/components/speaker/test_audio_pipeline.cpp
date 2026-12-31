#ifdef USE_HOST
#include <gtest/gtest.h>

#include <memory>
#include <string>

// Compile the production pipeline in this translation unit against the FreeRTOS doubles in __sdk.
#define USE_ESP32
#define USE_SPEAKER
#include "esphome/components/speaker/media_player/audio_pipeline.h"

#include "esphome/components/audio/audio_decoder.h"
#include "esphome/components/audio/audio_reader.h"
#include "esphome/components/ring_buffer/ring_buffer.h"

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

void finish_first_playback(AudioPipeline &pipeline) {
  pipeline.start_url("first");
  ASSERT_EQ(pipeline.process_state(), AudioPipelineState::PLAYING);
  ASSERT_NE(event_group_test::last_created, nullptr);
  // The first run ends with its tasks waiting for the next command: both finished bits stay set.
  event_group_test::last_created->bits =
      EventGroupBits::READER_MESSAGE_FINISHED | EventGroupBits::DECODER_MESSAGE_FINISHED;
  ASSERT_EQ(pipeline.process_state(), AudioPipelineState::STOPPED);
  // A second pass deletes the old tasks and calls finish() on the speaker.
  ASSERT_EQ(pipeline.process_state(), AudioPipelineState::STOPPED);
}

}  // namespace

TEST(AudioPipelineTest, StaleFinishedBitsDoNotStopNextUrl) {
  FakeSpeaker speaker;
  AudioPipeline pipeline(&speaker, 1024, false, "test", 1);
  finish_first_playback(pipeline);

  pipeline.start_url("second");
  EXPECT_EQ(pipeline.process_state(), AudioPipelineState::PLAYING);
  // With the tasks not scheduled yet, stale finished bits from the first run must not end the second one.
  EXPECT_EQ(pipeline.process_state(), AudioPipelineState::PLAYING);
  EXPECT_EQ(speaker.finish_calls, 1);
}

TEST(AudioPipelineTest, StaleFinishedBitsDoNotStopNextFile) {
  FakeSpeaker speaker;
  AudioPipeline pipeline(&speaker, 1024, false, "test", 1);
  finish_first_playback(pipeline);

  const audio::AudioFile file{};
  pipeline.start_file(&file);
  EXPECT_EQ(pipeline.process_state(), AudioPipelineState::PLAYING);
  EXPECT_EQ(pipeline.process_state(), AudioPipelineState::PLAYING);
  EXPECT_EQ(speaker.finish_calls, 1);
}

}  // namespace esphome::speaker::testing
#endif  // USE_HOST
