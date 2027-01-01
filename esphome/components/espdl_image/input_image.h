#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESPDL_RUNTIME

#include "esphome/components/espdl_runtime/espdl_runtime.h"

#include <cstddef>
#include <cstdint>

namespace esphome::espdl_image {

/// @brief Fills an image model's 1xHxWxC input tensor from an RGB888 frame.
class ImageInputPipeline final : public espdl_runtime::InputPipeline {
 public:
  /// Size of the incoming frame when it differs from the model's input; the
  /// pipeline scales it with nearest-neighbour sampling.
  void set_frame_geometry(int width, int height) {
    this->frame_width_ = width;
    this->frame_height_ = height;
  }
  void set_swap_red_blue(bool swap) { this->swap_red_blue_ = swap; }
  /// The model's input is (pixel - mean) / std_dev, with the pixel on the 0-255 scale.
  void set_normalization(float mean, float std_dev) {
    this->mean_ = mean;
    this->std_ = std_dev;
  }
  void set_invert(bool invert) { this->invert_ = invert; }

  bool accepts(dl::TensorBase *input) const override;
  bool fill(dl::TensorBase *input, const uint8_t *src, size_t size) override;

 protected:
  int frame_width_{0};   // 0 = the frame matches the model's input size
  int frame_height_{0};  // 0 = the frame matches the model's input size
  float mean_{0.0f};
  float std_{255.0f};
  bool invert_{false};
  bool swap_red_blue_{false};
  // Value lookup table, rebuilt by every fill() for the tensor type in use, so the types share the storage.
  union {
    int8_t lut_8_[256];
    int16_t lut_16_[256];
  };
};

}  // namespace esphome::espdl_image

#endif  // USE_ESPDL_RUNTIME
