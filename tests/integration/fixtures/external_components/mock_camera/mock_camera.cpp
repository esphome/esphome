#include "mock_camera.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::mock_camera {

static const char *const TAG = "mock_camera";

void MockCameraImageReader::consume_data(size_t consumed) {
  if (this->offset_ == 0)
    this->first_chunk_ms_ = millis();
  this->offset_ += consumed;
  this->parent_->on_chunk_sent(this->available());
  if (this->available() == 0)
    this->parent_->on_image_sent(millis() - this->first_chunk_ms_);
}

void MockCamera::on_chunk_sent(size_t left) {
  this->pass_chunks_++;
  const uint32_t now = millis();
  if (this->blocked_ && this->chunks_after_block_++ == 0)
    this->first_chunk_after_block_ms_ = now;
  this->last_chunk_ms_ = now;
  this->bytes_left_ = static_cast<uint32_t>(left);
  delay(this->chunk_delay_ms_);
}

void MockCamera::on_image_sent(uint32_t send_ms) {
  if (send_ms > this->longest_send_ms_) {
    this->longest_send_ms_ = send_ms;
    ESP_LOGI(TAG, "Longest image send: %u ms", this->longest_send_ms_);
  }
  if (this->blocked_) {
    ESP_LOGI(TAG, "Rest of a blocked image: %u chunks in %u ms", this->chunks_after_block_,
             millis() - this->first_chunk_after_block_ms_);
    this->blocked_ = false;
    this->chunks_after_block_ = 0;
  }
}

void MockCamera::loop() {
  // Called once per main loop pass, so the chunks counted since the last call went out in one pass
  if (this->pass_chunks_ > this->most_pass_chunks_) {
    this->most_pass_chunks_ = this->pass_chunks_;
    ESP_LOGI(TAG, "Most chunks sent in one loop pass: %u", this->most_pass_chunks_);
  }
  this->pass_chunks_ = 0;

  // millis(), not the loop start time: a chunk sent earlier in this pass is newer than that
  if (this->bytes_left_ > 0 && !this->blocked_ && millis() - this->last_chunk_ms_ >= BLOCKED_MS) {
    this->blocked_ = true;
    ESP_LOGI(TAG, "Image sending blocked with %u bytes left", this->bytes_left_);
  }

  uint8_t requesters = this->single_requesters_ | this->stream_requesters_;
  if (requesters == 0)
    return;
  uint32_t now = App.get_loop_component_start_time();
  if (now - this->last_frame_ms_ < FRAME_INTERVAL_MS)
    return;
  this->last_frame_ms_ = now;
  this->single_requesters_ = 0;

  auto image = std::make_shared<MockCameraImage>(this->image_size_, this->frame_counter_, requesters);
  ESP_LOGV(TAG, "Producing frame %u (%u bytes, requesters 0x%02X)", this->frame_counter_, this->image_size_,
           requesters);
  this->frame_counter_++;
  for (auto *listener : this->listeners_) {
    listener->on_camera_image(image);
  }
}

void MockCamera::dump_config() { ESP_LOGCONFIG(TAG, "Mock Camera (%u byte frames)", this->image_size_); }

}  // namespace esphome::mock_camera
