#include "camera.h"

#include "esphome/core/application.h"

namespace esphome::camera {

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
Camera *Camera::global_camera = nullptr;

Camera::Camera() {
  if (global_camera != nullptr) {
    this->status_set_error(LOG_STR("Multiple cameras are configured, but only one is supported."));
    this->mark_failed();
    return;
  }

  global_camera = this;
}

Camera *Camera::instance() { return global_camera; }

void SharedImageReader::set_image(std::shared_ptr<CameraImage> image) {
  this->image_ = std::move(image);
  this->offset_ = 0;
}

size_t SharedImageReader::available() const {
  if (!this->image_)
    return 0;
  return this->image_->get_data_length() - this->offset_;
}

uint8_t *SharedImageReader::peek_data_buffer() { return this->image_->get_data_buffer() + this->offset_; }

void SharedImageReader::consume_data(size_t consumed) { this->offset_ += consumed; }

// The camera hands the frame back on its next loop; wake it so a long loop interval does not hold the next frame
void SharedImageReader::return_image() {
  this->image_.reset();
  App.wake_loop_threadsafe();
}

// Called at setup by the consumers; a pointer array grown by one, without std::vector's code
void RequestTrackingCamera::add_listener(CameraListener *listener) {
  uint16_t capacity;
  this->listeners_ = static_cast<CameraListener **>(
      callback_manager_grow(this->listeners_, this->listener_count_, capacity, sizeof(CameraListener *)));
  this->listeners_[this->listener_count_++] = listener;
}

void RequestTrackingCamera::setup_idle_requests_() {
  if (this->idle_update_interval_ == 0)
    return;
  this->set_interval(this->idle_update_interval_, [this]() {
    // Also not while a frame is on its way
    if (!this->has_requested_image_() && this->pending_requesters_ == 0)
      this->request_image(IDLE);
  });
}

// Called from the web server's task too: wake the loop so a long loop interval does not delay the frame
void RequestTrackingCamera::request_image(CameraRequester requester) {
  this->single_requesters_ |= (1U << requester);
  App.wake_loop_threadsafe();
}

void RequestTrackingCamera::start_stream(CameraRequester requester) {
  this->defer([this]() {
    for (uint8_t i = 0; i < this->listener_count_; i++)
      this->listeners_[i]->on_stream_start();
    this->on_stream_change(true);
  });
  this->stream_requesters_ |= (1U << requester);
  App.wake_loop_threadsafe();
}

void RequestTrackingCamera::stop_stream(CameraRequester requester) {
  this->defer([this]() {
    for (uint8_t i = 0; i < this->listener_count_; i++)
      this->listeners_[i]->on_stream_stop();
    this->on_stream_change(false);
  });
  this->stream_requesters_ &= ~(1U << requester);
}

}  // namespace esphome::camera
