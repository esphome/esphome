#pragma once

#include "esphome/core/defines.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include <atomic>
#include <cstdint>
#include <memory>

#include "esphome/components/camera/camera.h"
#include "esphome/components/camera/decoder.h"
#include "esphome/components/tflite_micro_runtime/tflite_micro_runtime.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/static_task.h"

namespace esphome::tflite_camera {

/// Decodes frames from a camera and runs the image model on them, on a task of its own.
///
/// The main loop asks the camera for a frame whenever the task is free and the interval has
/// passed, and hands the frame to the task; a frame that arrives while the task still works on
/// the previous one is dropped, so the loop never waits for an inference.
class TFLiteCamera final : public Component, public camera::CameraListener {
 public:
  explicit TFLiteCamera(tflite_micro_runtime::TFLiteMicroHelper *runtime) : runtime_(runtime) {}

  void set_camera(camera::Camera *camera) { this->camera_ = camera; }
  void set_decoder(camera::Decoder *decoder) { this->decoder_ = decoder; }
  /// Minimum time between two inferences; a frame that arrives sooner is dropped.
  void set_min_interval(uint32_t ms) { this->min_interval_ms_ = ms; }

  void setup() override;
  void loop() override;
  void dump_config() override;
  void on_camera_image(const std::shared_ptr<camera::CameraImage> &image) override;

 protected:
  static void inference_task(void *param);
  /// Whether the task is free, the model loaded and the interval passed.
  bool wants_frame_() const;
  /// On the task: decode the frame handed over, then run the model on it.
  void process_frame_();

  tflite_micro_runtime::TFLiteMicroHelper *runtime_;
  camera::Camera *camera_{nullptr};
  camera::Decoder *decoder_{nullptr};
  StaticTask task_;
  /// The frame handed to the task; guarded by frame_mutex_.
  std::shared_ptr<camera::CameraImage> frame_;
  Mutex frame_mutex_;
  uint32_t min_interval_ms_{0};
  uint32_t last_run_ms_{0};
  /// Set by the main loop when it hands over a frame, cleared by the task when it is done with it.
  std::atomic<uint8_t> busy_{0};
};

}  // namespace esphome::tflite_camera

#endif  // USE_TFLITE_MICRO_HELPER
