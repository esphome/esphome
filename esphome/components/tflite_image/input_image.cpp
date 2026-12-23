#include "input_image.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "esphome/core/log.h"

namespace esphome::tflite_image {

ESPHOME_LOG_TAG(TAG, "tflite_image");

namespace {
/// A pixel value after inversion, still on the 0-255 scale.
float unit_value(uint8_t value, bool invert) {
  return invert ? 255.0f - static_cast<float>(value) : static_cast<float>(value);
}

/// Gray level of an RGB888 pixel (Rec. 601 weights, integer arithmetic).
uint8_t luminance(const uint8_t *rgb) {
  return static_cast<uint8_t>((77 * rgb[0] + 150 * rgb[1] + 29 * rgb[2] + 128) >> 8);
}

/// A quantized tensor stores scaled values, so 0-1 normalized input must be scaled back.
/// The result is clamped to the range of the tensor's integer type.
int quantized_value(const TfLiteTensor *input, float unit, bool normalize, int min_value, int max_value) {
  const float scaled = normalize ? unit / 255.0f : unit;
  const float scale = input->params.scale != 0.0f ? input->params.scale : 1.0f;
  // Saturate before rounding: a very small scale gives a value that does not fit an integer.
  const float quantized = scaled / scale + static_cast<float>(input->params.zero_point);
  return static_cast<int>(
      std::lround(std::clamp(quantized, static_cast<float>(min_value), static_cast<float>(max_value))));
}
}  // namespace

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
  if (frame_width <= 0 || frame_height <= 0) {
    ESP_LOGE(TAG, "Unusable frame size %dx%d", frame_width, frame_height);
    return false;
  }
  // The frame size comes from the decoded image, so check the multiplication before trusting it.
  const size_t frame_pixels = static_cast<size_t>(frame_width) * static_cast<size_t>(frame_height);
  if (frame_pixels > SIZE_MAX / 3 || size < frame_pixels * 3) {
    ESP_LOGE(TAG, "Frame is %zu bytes, shorter than the %zu an %dx%d RGB888 frame needs", size, frame_pixels * 3,
             frame_width, frame_height);
    return false;
  }
#ifdef USE_TFLITE_IMAGE_LUT
  const bool scaled = frame_width != this->width_ || frame_height != this->height_;
  if (this->channel_order_ == ChannelOrder::CHANNEL_ORDER_GRAY && this->channels_ != 1) {
    ESP_LOGE(TAG, "A GRAY model needs a single-channel tensor");
    return false;
  }
  const bool gray = this->channels_ == 1;
  const bool swap = this->channel_order_ == ChannelOrder::CHANNEL_ORDER_BGR;

  // Inversion, normalization and quantization only depend on the 0-255 source value, so they are
  // evaluated once per value into a lookup table and every pixel is then a single table read.
  auto build_lut = [this](auto *lut, auto convert) {
    for (int value = 0; value < 256; value++)
      lut[value] = convert(unit_value(static_cast<uint8_t>(value), this->invert_));
  };

  // One pass over the model's pixels, writing each element through the lookup table.
  // The source frame is sampled with nearest-neighbour scaling: the source column steps with an
  // integer step and a carry instead of a division per pixel, and gives the same column as x * frame_width / width.
  const size_t column_step = static_cast<size_t>(frame_width / this->width_);
  const int column_carry = frame_width % this->width_;
  auto fill_with = [&](auto *dst, const auto *lut) {
    size_t pixel = 0;
    for (int y = 0; y < this->height_; y++) {
      const size_t source_row = scaled ? static_cast<size_t>(y) * frame_height / this->height_ : y;
      const uint8_t *row = src + source_row * frame_width * 3;
      size_t source_x = 0;
      int remainder = 0;
      for (int x = 0; x < this->width_; x++, pixel++) {
        const uint8_t *rgb = row + (scaled ? source_x : static_cast<size_t>(x)) * 3;
        if (gray) {
          dst[pixel] = lut[luminance(rgb)];
        } else {
          dst[pixel * 3] = lut[rgb[swap ? 2 : 0]];
          dst[pixel * 3 + 1] = lut[rgb[1]];
          dst[pixel * 3 + 2] = lut[rgb[swap ? 0 : 2]];
        }
        if (scaled) {
          source_x += column_step;
          remainder += column_carry;
          if (remainder >= this->width_) {
            remainder -= this->width_;
            source_x++;
          }
        }
      }
    }
  };
#else
  const bool scaled = frame_width != this->width_ || frame_height != this->height_;
  // Nearest-neighbour sampling of the source frame into the model's input size.
  auto source_pixel = [&](size_t pixel) -> size_t {
    if (!scaled)
      return pixel;
    const int x = pixel % this->width_;
    const int y = pixel / this->width_;
    return static_cast<size_t>(y * frame_height / this->height_) * frame_width +
           static_cast<size_t>(x * frame_width / this->width_);
  };
  if (this->channel_order_ == ChannelOrder::CHANNEL_ORDER_GRAY && this->channels_ != 1) {
    ESP_LOGE(TAG, "A GRAY model needs a single-channel tensor");
    return false;
  }
  const bool gray = this->channels_ == 1;
  const bool swap = this->channel_order_ == ChannelOrder::CHANNEL_ORDER_BGR;

  // One pass over the model's pixels, writing each value through `convert`, which
  // takes the (inverted) 0-255 value and returns the tensor's element.
  auto fill_with = [&](auto *dst, auto convert) {
    for (size_t pixel = 0; pixel < pixels; pixel++) {
      const uint8_t *rgb = src + source_pixel(pixel) * 3;
      if (gray) {
        dst[pixel] = convert(unit_value(luminance(rgb), this->invert_));
        continue;
      }
      for (int channel = 0; channel < 3; channel++) {
        const int source = swap ? 2 - channel : channel;
        dst[pixel * 3 + channel] = convert(unit_value(rgb[source], this->invert_));
      }
    }
  };
#endif  // USE_TFLITE_IMAGE_LUT
  if (input->data.raw == nullptr) {
    ESP_LOGE(TAG, "Input tensor has no data");
    return false;
  }
  switch (input->type) {
#ifdef USE_TFLITE_IMAGE_LUT
#ifdef USE_TFLITE_IMAGE_FLOAT32
    case kTfLiteFloat32:
      build_lut(this->lut_f32_, [this](float unit) { return this->normalize_ ? unit / 255.0f : unit; });
      fill_with(input->data.f, this->lut_f32_);
      return true;
#endif
    case kTfLiteUInt8:
      build_lut(this->lut_8_, [this, input](float unit) {
        return static_cast<uint8_t>(quantized_value(input, unit, this->normalize_, 0, UINT8_MAX));
      });
      fill_with(input->data.uint8, this->lut_8_);
      return true;
    case kTfLiteInt8:
      build_lut(reinterpret_cast<int8_t *>(this->lut_8_), [this, input](float unit) {
        return static_cast<int8_t>(quantized_value(input, unit, this->normalize_, INT8_MIN, INT8_MAX));
      });
      fill_with(input->data.int8, reinterpret_cast<const int8_t *>(this->lut_8_));
      return true;
#else
    case kTfLiteFloat32:
      fill_with(input->data.f, [this](float unit) { return this->normalize_ ? unit / 255.0f : unit; });
      return true;
    case kTfLiteUInt8:
      fill_with(input->data.uint8, [this, input](float unit) {
        return static_cast<uint8_t>(quantized_value(input, unit, this->normalize_, 0, UINT8_MAX));
      });
      return true;
    case kTfLiteInt8:
      fill_with(input->data.int8, [this, input](float unit) {
        return static_cast<int8_t>(quantized_value(input, unit, this->normalize_, INT8_MIN, INT8_MAX));
      });
      return true;
#endif  // USE_TFLITE_IMAGE_LUT
    default:
      break;
  }

  ESP_LOGE(TAG, "Unsupported input tensor type %d", input->type);
  return false;
}

}  // namespace esphome::tflite_image

#endif  // USE_TFLITE_MICRO_HELPER
