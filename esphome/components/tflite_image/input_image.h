#pragma once

#include "esphome/core/defines.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include <cstddef>
#include <cstdint>

#include "esphome/components/tflite_micro_runtime/tflite_micro_runtime.h"

namespace esphome::tflite_image {

enum class ChannelOrder : uint8_t {
  CHANNEL_ORDER_RGB,
  CHANNEL_ORDER_BGR,
  CHANNEL_ORDER_GRAY,
};

/// @brief Fills an image model's input tensor from an RGB888 frame.
class ImageInputPipeline final : public tflite_micro_runtime::InputPipeline {
 public:
  void set_geometry(int width, int height, int channels) {
    this->width_ = width;
    this->height_ = height;
    this->channels_ = channels;
  }
  /// Size of the incoming frame when it differs from the model's input; the
  /// pipeline scales it with nearest-neighbour sampling.
  void set_frame_geometry(int width, int height) override {
    this->frame_width_ = width;
    this->frame_height_ = height;
  }
  void get_frame_geometry(int *width, int *height) const override {
    *width = this->frame_width_;
    *height = this->frame_height_;
  }
  void set_channel_order(ChannelOrder order) { this->channel_order_ = order; }
  /// The model's input is (pixel - mean) / std_dev, with the pixel on the 0-255 scale.
  void set_normalization(float mean, float std_dev) {
    this->mean_ = mean;
    this->std_ = std_dev;
  }
  void set_invert(bool invert) { this->invert_ = invert; }

  bool fill(TfLiteTensor *input, const uint8_t *src, size_t size) override;
  const char *name() const override { return "image"; }

 protected:
  int width_{0};
  int height_{0};
  int channels_{0};
  int frame_width_{0};   // 0 = the frame matches the model's input size
  int frame_height_{0};  // 0 = the frame matches the model's input size
  ChannelOrder channel_order_{ChannelOrder::CHANNEL_ORDER_RGB};
  float mean_{0.0f};
  float std_{1.0f};
  bool invert_{false};
  // Value lookup table, rebuilt by every fill() for the tensor type in use, so the types share the storage.
  // The float table is four times larger and only present when a model has a float32 input.
  union {
    uint8_t lut_8_[256];
#ifdef USE_TFLITE_IMAGE_FLOAT32
    float lut_f32_[256];
#endif
  };
};

}  // namespace esphome::tflite_image

#endif  // USE_TFLITE_MICRO_HELPER
