#pragma once

#ifdef USE_ESP32

#include <atomic>
#include <cinttypes>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "esphome/components/camera/camera.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"

struct httpd_req;  // NOLINT(readability-identifier-naming)

namespace esphome::esp32_camera_web_server {

enum Mode { STREAM, SNAPSHOT };

class CameraWebServer final : public Component, public camera::CameraListener {
 public:
  CameraWebServer();
  ~CameraWebServer();

  void setup() override;
  void on_shutdown() override;
  void dump_config() override;
  float get_setup_priority() const override;
  void set_port(uint16_t port) { this->port_ = port; }
  void set_mode(Mode mode) { this->mode_ = mode; }
  void loop() override;

  /// CameraListener interface
  void on_camera_image(const std::shared_ptr<camera::CameraImage> &image) override;

 protected:
  std::shared_ptr<camera::CameraImage> wait_for_image_();
  esp_err_t handler_(struct httpd_req *req);
  esp_err_t streaming_handler_(struct httpd_req *req);
  esp_err_t snapshot_handler_(struct httpd_req *req);

  uint16_t port_{0};
  void *httpd_{nullptr};
  SemaphoreHandle_t semaphore_{nullptr};
  std::shared_ptr<camera::CameraImage> image_;
  // Set by the main loop and the web server task
  std::atomic<bool> running_{false};
  std::atomic<bool> stopping_{false};
  // Socket of the request being handled, or -1; on_shutdown() shuts it down to end a blocked send
  std::atomic<int> client_fd_{-1};
  Mode mode_{STREAM};
};

}  // namespace esphome::esp32_camera_web_server

#endif  // USE_ESP32
