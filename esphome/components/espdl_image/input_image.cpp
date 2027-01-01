#include "input_image.h"

#ifdef USE_ESPDL_RUNTIME

#include "esphome/components/image_fill/image_fill.h"
#include "esphome/core/log.h"

#include "dl_tensor_base.hpp"
#include "dl_tool.hpp"

#include <cmath>

namespace esphome::espdl_image {

ESPHOME_LOG_TAG(TAG, "espdl_image");

bool ImageInputPipeline::accepts(dl::TensorBase *input) const {
  const auto &shape = input->shape;
  if (shape.size() != 4 || shape[0] != 1 || shape[1] <= 0 || shape[2] <= 0 || (shape[3] != 1 && shape[3] != 3)) {
    ESP_LOGE(TAG, "Model input is not a 1xHxWxC image with 1 or 3 channels");
    return false;
  }
  // The dimensions come from the model file and size_t is 32 bits, so check each multiplication.
  const size_t height = shape[1];
  const size_t width = shape[2];
  const size_t channels = shape[3];
  if (width > SIZE_MAX / height || width * height > SIZE_MAX / channels ||
      width * height * channels != static_cast<size_t>(input->get_size())) {
    ESP_LOGE(TAG, "Model input dimensions do not match its size");
    return false;
  }
  if (input->dtype != dl::DATA_TYPE_INT8 && input->dtype != dl::DATA_TYPE_INT16) {
    ESP_LOGE(TAG, "Model input must be int8 or int16, got %s", input->get_dtype_string());
    return false;
  }
  return true;
}

bool ImageInputPipeline::fill(dl::TensorBase *input, const uint8_t *src, size_t size) {
  const int width = input->shape[2];
  const int height = input->shape[1];
  const bool gray = input->shape[3] == 1;
  const int frame_width = this->frame_width_ > 0 ? this->frame_width_ : width;
  const int frame_height = this->frame_height_ > 0 ? this->frame_height_ : height;
  // The frame size comes from the decoded image, so check the multiplication before trusting it. A buffer of any other
  // size holds a frame of another geometry, which would be sampled scrambled.
  const size_t frame_pixels = static_cast<size_t>(frame_width) * static_cast<size_t>(frame_height);
  if (frame_pixels > SIZE_MAX / 3 || size != frame_pixels * 3) {
    ESP_LOGE(TAG, "Frame is %zu bytes, but an %dx%d RGB888 frame has %zu", size, frame_width, frame_height,
             frame_pixels * 3);
    return false;
  }

  // A quantized tensor holds value / 2^exponent. Normalization and quantization only depend on the 0-255 source
  // value, so they are evaluated once per value into a lookup table and every pixel is then a single table read.
  const float scale = std::ldexp(1.0f, input->get_exponent());
  auto fill_with = [&](auto *dst, auto *lut, int min_value, int max_value) {
    for (int value = 0; value < 256; value++) {
      const float normalized =
          image_fill::normalized_value(static_cast<uint8_t>(value), this->invert_, this->mean_, this->std_);
      // Rounded as ESP-DL does on this chip, which differs from TFLite at halves.
      lut[value] = dl::tool::round(image_fill::scaled_value(normalized, scale, 0, min_value, max_value));
    }
    image_fill::fill_from_frame(dst, lut, src, frame_width, frame_height, width, height, gray, this->swap_red_blue_);
  };

  if (input->dtype == dl::DATA_TYPE_INT8) {
    fill_with(input->get_element_ptr<int8_t>(), this->lut_8_, INT8_MIN, INT8_MAX);
  } else {
    fill_with(input->get_element_ptr<int16_t>(), this->lut_16_, INT16_MIN, INT16_MAX);
  }
  return true;
}

}  // namespace esphome::espdl_image

#endif  // USE_ESPDL_RUNTIME
