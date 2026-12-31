#pragma once

#include "esphome/components/camera/camera.h"
#include "esphome/core/component.h"

#include <memory>
#include <vector>

namespace esphome::mock_camera {

/** Deterministic in-memory camera image.
 *  Byte i of frame N is (N + i) & 0xFF so tests can validate
 *  reassembled data from just the first byte.
 */
class MockCameraImage : public camera::CameraImage {
 public:
  MockCameraImage(size_t size, uint8_t frame_counter, uint8_t requesters)
      : data_(new uint8_t[size]), size_(size), requesters_(requesters) {
    for (size_t i = 0; i < size; i++) {
      this->data_[i] = static_cast<uint8_t>(frame_counter + i);
    }
  }
  uint8_t *get_data_buffer() override { return this->data_.get(); }
  size_t get_data_length() override { return this->size_; }
  bool was_requested_by(camera::CameraRequester requester) const override {
    return (this->requesters_ & (1 << requester)) != 0;
  }

 protected:
  std::unique_ptr<uint8_t[]> data_;
  size_t size_;
  uint8_t requesters_;
};

class MockCamera;

class MockCameraImageReader : public camera::CameraImageReader {
 public:
  explicit MockCameraImageReader(MockCamera *parent) : parent_(parent) {}
  void set_image(std::shared_ptr<camera::CameraImage> image) override {
    this->image_ = std::move(image);
    this->offset_ = 0;
  }
  size_t available() const override { return this->image_ ? this->image_->get_data_length() - this->offset_ : 0; }
  uint8_t *peek_data_buffer() override { return this->image_->get_data_buffer() + this->offset_; }
  void consume_data(size_t consumed) override;
  void return_image() override {
    this->image_.reset();
    this->offset_ = 0;
  }

 protected:
  std::shared_ptr<camera::CameraImage> image_;
  MockCamera *parent_;
  size_t offset_{0};
  uint32_t first_chunk_ms_{0};
};

/** Virtual camera producing deterministic frames on request or stream. */
class MockCamera : public camera::Camera {
 public:
  void loop() override;
  void dump_config() override;

  void add_listener(camera::CameraListener *listener) override { this->listeners_.push_back(listener); }
  camera::CameraImageReader *create_image_reader() override { return new MockCameraImageReader(this); }
  void request_image(camera::CameraRequester requester) override { this->single_requesters_ |= (1 << requester); }
  void start_stream(camera::CameraRequester requester) override { this->stream_requesters_ |= (1 << requester); }
  void stop_stream(camera::CameraRequester requester) override { this->stream_requesters_ &= ~(1 << requester); }

  void set_image_size(uint32_t size) { this->image_size_ = size; }
  void set_chunk_delay_ms(uint32_t chunk_delay_ms) { this->chunk_delay_ms_ = chunk_delay_ms; }
  /// A reader gave a chunk to the API, with left bytes still to send: counts it and waits chunk_delay, the time
  /// a device needs to send one
  void on_chunk_sent(size_t left);
  /// A reader gave the last chunk of an image to the API, send_ms after the first one
  void on_image_sent(uint32_t send_ms);

 protected:
  static constexpr uint32_t FRAME_INTERVAL_MS = 50;
  // No chunk for this long while an image is not sent completely: every client's socket is full
  static constexpr uint32_t BLOCKED_MS = 100;

  // Members ordered largest to smallest to minimize padding
  std::vector<camera::CameraListener *> listeners_;
  uint32_t image_size_{1024};
  uint32_t last_frame_ms_{0};
  uint32_t chunk_delay_ms_{0};
  uint32_t pass_chunks_{0};
  uint32_t most_pass_chunks_{0};
  uint32_t longest_send_ms_{0};
  uint32_t last_chunk_ms_{0};
  uint32_t bytes_left_{0};
  uint32_t first_chunk_after_block_ms_{0};
  uint32_t chunks_after_block_{0};
  uint8_t frame_counter_{0};
  uint8_t single_requesters_{0};
  uint8_t stream_requesters_{0};
  bool blocked_{false};
};

}  // namespace esphome::mock_camera
