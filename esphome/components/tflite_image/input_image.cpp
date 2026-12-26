#include "input_image.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include <cstdint>

#include "esphome/components/tflite_image_fill/image_fill.h"
#include "esphome/core/log.h"

namespace esphome::tflite_image {

using tflite_image_fill::fill_from_frame;
using tflite_image_fill::normalized_value;
using tflite_image_fill::quantized_value;

ESPHOME_LOG_TAG(TAG, "tflite_image");

bool ImageInputPipeline::fill(TfLiteTensor *input, const uint8_t *src, size_t size) {
  if (input == nullptr || src == nullptr) {
    ESP_LOGE(TAG, "fill called without a tensor or a frame");
    return false;
  }
  if (this->width_ <= 0 || this->height_ <= 0 || (this->channels_ != 1 && this->channels_ != 3)) {
    ESP_LOGE(TAG, "Unusable geometry %dx%dx%d", this->width_, this->height_, this->channels_);
    return false;
  }
  const size_t pixels = static_cast<size_t>(this->width_) * this->height_;
  const size_t needed = pixels * this->channels_ * (input->type == kTfLiteFloat32 ? 4 : 1);
  if (static_cast<size_t>(input->bytes) != needed) {
    ESP_LOGE(TAG, "The input tensor is %zu bytes, the configured %dx%dx%d needs %zu", static_cast<size_t>(input->bytes),
             this->width_, this->height_, this->channels_, needed);
    return false;
  }
  const int frame_width = this->frame_width_ > 0 ? this->frame_width_ : this->width_;
  const int frame_height = this->frame_height_ > 0 ? this->frame_height_ : this->height_;
  // The frame size comes from the decoded image, so check the multiplication before trusting it. A buffer of any other
  // size holds a frame of another geometry, which would be sampled scrambled.
  const size_t frame_pixels = static_cast<size_t>(frame_width) * static_cast<size_t>(frame_height);
  if (frame_pixels > SIZE_MAX / 3 || size != frame_pixels * 3) {
    ESP_LOGE(TAG, "Frame is %zu bytes, but an %dx%d RGB888 frame has %zu", size, frame_width, frame_height,
             frame_pixels * 3);
    return false;
  }
  if (this->channel_order_ == ChannelOrder::CHANNEL_ORDER_GRAY && this->channels_ != 1) {
    ESP_LOGE(TAG, "A GRAY model needs a single-channel tensor");
    return false;
  }
  if (input->data.raw == nullptr) {
    ESP_LOGE(TAG, "Input tensor has no data");
    return false;
  }

  // Inversion, normalization and quantization only depend on the 0-255 source value, so they are
  // evaluated once per value into a lookup table and every pixel is then a single table read.
  auto fill_with = [&](auto *dst, auto *lut, auto convert) {
    for (int value = 0; value < 256; value++)
      lut[value] = convert(normalized_value(static_cast<uint8_t>(value), this->invert_, this->mean_, this->std_));
    fill_from_frame(dst, lut, src, frame_width, frame_height, this->width_, this->height_, this->channels_ == 1,
                    this->channel_order_ == ChannelOrder::CHANNEL_ORDER_BGR);
  };
  auto quantize = [input](float value, int min_value, int max_value) {
    return quantized_value(value, input->params.scale, input->params.zero_point, min_value, max_value);
  };

  switch (input->type) {
#ifdef USE_TFLITE_IMAGE_FLOAT32
    case kTfLiteFloat32:
      fill_with(input->data.f, this->lut_f32_, [](float value) { return value; });
      return true;
#endif
    case kTfLiteUInt8:
      fill_with(input->data.uint8, this->lut_8_,
                [&quantize](float value) { return static_cast<uint8_t>(quantize(value, 0, UINT8_MAX)); });
      return true;
    case kTfLiteInt8:
      fill_with(input->data.int8, reinterpret_cast<int8_t *>(this->lut_8_),
                [&quantize](float value) { return static_cast<int8_t>(quantize(value, INT8_MIN, INT8_MAX)); });
      return true;
    default:
      break;
  }

  ESP_LOGE(TAG, "Unsupported input tensor type %d", input->type);
  return false;
}

}  // namespace esphome::tflite_image

#endif  // USE_TFLITE_MICRO_HELPER
