#include "esp32_hardware_jpeg_encoder.h"

#if defined(USE_ESP32_HARDWARE_JPEG_ENCODER) && defined(USE_ESP32_VARIANT_ESP32P4)

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "esphome/core/log.h"

namespace esphome::camera_encoder {

ESPHOME_LOG_TAG(TAG, "camera_encoder");

/// Far longer than the codec needs for any frame; only stops a stuck transfer.
static constexpr int ENCODE_TIMEOUT_MS = 5000;
static constexpr size_t MAX_BYTES_PER_PIXEL = 4;

static uint8_t *alloc_codec_buffer(jpeg_enc_buffer_alloc_direction_t direction, size_t size, size_t *allocated) {
  jpeg_encode_memory_alloc_cfg_t config{};
  config.buffer_direction = direction;
  return static_cast<uint8_t *>(jpeg_alloc_encoder_mem(size, &config, allocated));
}

static const LogString *chroma_subsampling_to_str(jpeg_down_sampling_type_t chroma_subsampling) {
  switch (chroma_subsampling) {
    case JPEG_DOWN_SAMPLING_YUV444:
      return LOG_STR("4:4:4");
    case JPEG_DOWN_SAMPLING_YUV422:
      return LOG_STR("4:2:2");
    default:
      return LOG_STR("4:2:0");
  }
}

bool ESP32HardwareJPEGEncoderBuffer::set_buffer_size(size_t size) {
  if (size > this->capacity_) {
    size_t allocated = 0;
    uint8_t *data = alloc_codec_buffer(JPEG_ENC_ALLOC_OUTPUT_BUFFER, size, &allocated);
    if (data == nullptr)
      return false;
    free(this->data_);  // NOLINT(cppcoreguidelines-no-malloc)
    this->data_ = data;
    this->capacity_ = allocated;
  }
  this->size_ = size;
  return true;
}

bool ESP32HardwareJPEGEncoder::swap_rgb565_(const uint8_t *frame, size_t length) {
  // Made on the first frame, when its size is known, and only replaced for a larger one
  if (length > this->rgb565_capacity_) {
    size_t allocated = 0;
    uint8_t *data = alloc_codec_buffer(JPEG_ENC_ALLOC_INPUT_BUFFER, length, &allocated);
    if (data == nullptr) {
      ESP_LOGE(TAG, "Failed to allocate %zu bytes for the input frame", length);
      return false;
    }
    free(this->rgb565_);  // NOLINT(cppcoreguidelines-no-malloc)
    this->rgb565_ = data;
    this->rgb565_capacity_ = allocated;
  }
  // Two pixels at a time, in one pass: most of the time goes to reading and writing PSRAM
  size_t i = 0;
  for (; i + 4 <= length; i += 4) {
    uint32_t pair;
    std::memcpy(&pair, frame + i, 4);
    pair = ((pair & 0x00FF00FF) << 8) | ((pair >> 8) & 0x00FF00FF);
    std::memcpy(this->rgb565_ + i, &pair, 4);
  }
  // The last pixel of an image with an odd number of pixels
  if (i + 2 <= length) {
    this->rgb565_[i] = frame[i + 1];
    this->rgb565_[i + 1] = frame[i];
  }
  return true;
}

camera::EncoderError ESP32HardwareJPEGEncoder::encode_pixels(camera::CameraImageSpec *spec, camera::Buffer *pixels) {
  jpeg_encode_cfg_t config{};
  config.width = spec->width;
  config.height = spec->height;
  config.image_quality = this->quality_;
  switch (spec->format) {
    case camera::PIXEL_FORMAT_GRAYSCALE:
      config.src_type = JPEG_ENCODE_IN_FORMAT_GRAY;
      config.sub_sample = JPEG_DOWN_SAMPLING_GRAY;
      break;
    case camera::PIXEL_FORMAT_RGB565:
      config.src_type = JPEG_ENCODE_IN_FORMAT_RGB565;
      config.sub_sample = this->chroma_subsampling_;
      break;
    case camera::PIXEL_FORMAT_BGR888:
      // The codec reads 24-bit pixels in B, G, R order, the same as PIXEL_FORMAT_BGR888.
      config.src_type = JPEG_ENCODE_IN_FORMAT_RGB888;
      config.sub_sample = this->chroma_subsampling_;
      break;
    default:
      ESP_LOGE(TAG, "Unsupported pixel format %u", static_cast<unsigned>(spec->format));
      return camera::ENCODER_ERROR_CONFIGURATION;
  }

  const uint8_t *input = pixels->get_data_buffer();
  const size_t input_length = pixels->get_data_length();
  // ESP-IDF 5.5 does not check this and would read past the end
  if (input_length < spec->bytes_per_image()) {
    ESP_LOGE(TAG, "%zu bytes is too short for a %ux%u image", input_length, spec->width, spec->height);
    return camera::ENCODER_ERROR_CONFIGURATION;
  }

  if (this->engine_ == nullptr) {
    jpeg_encode_engine_cfg_t engine_config{};
    engine_config.timeout_ms = ENCODE_TIMEOUT_MS;
    esp_err_t err = jpeg_new_encoder_engine(&engine_config, &this->engine_);
    if (err != ESP_OK) {
      this->engine_ = nullptr;
      ESP_LOGE(TAG, "Encoder engine setup failed: %s", esp_err_to_name(err));
      return camera::ENCODER_ERROR_CONFIGURATION;
    }
  }

  // Frames have the high byte of an RGB565 pixel first, the codec reads the low byte first
  if (spec->format == camera::PIXEL_FORMAT_RGB565) {
    if (!this->swap_rgb565_(input, input_length))
      return camera::ENCODER_ERROR_SKIP_FRAME;
    input = this->rgb565_;
  }

  uint32_t encoded = 0;
  // Without an output buffer (its allocation at boot failed) this takes the same path as a full one.
  esp_err_t err = ESP_ERR_INVALID_STATE;
  if (this->output_->get_data() != nullptr) {
    err = jpeg_encoder_process(this->engine_, &config, input, input_length, this->output_->get_data(),
                               this->output_->get_max_size(), &encoded);
  }
  if (err == ESP_OK) {
    this->output_->set_buffer_size(encoded);
    return camera::ENCODER_ERROR_SUCCESS;
  }
  if (err != ESP_ERR_INVALID_STATE) {
    ESP_LOGW(TAG, "Encoding failed: %s", esp_err_to_name(err));
    return camera::ENCODER_ERROR_SKIP_FRAME;
  }
  // The error also means that the codec failed, so the buffer stops growing at a size that real images do not reach.
  const size_t capacity = this->output_->get_max_size();
  const size_t largest = MAX_BYTES_PER_PIXEL * spec->width * spec->height;
  if (capacity >= largest) {
    ESP_LOGW(TAG, "Encoding failed, or the image does not fit the %zu byte output buffer; try a lower quality",
             capacity);
    return camera::ENCODER_ERROR_SKIP_FRAME;
  }
  if (this->buffer_expand_size_ == 0) {
    ESP_LOGW(TAG, "Image does not fit the %zu byte output buffer", capacity);
    return camera::ENCODER_ERROR_SKIP_FRAME;
  }
  const size_t new_size = std::min(capacity + this->buffer_expand_size_, largest);
  if (!this->output_->set_buffer_size(new_size)) {
    ESP_LOGE(TAG, "Failed to expand the output buffer to %zu bytes", new_size);
    this->buffer_expand_size_ = 0;
    return camera::ENCODER_ERROR_SKIP_FRAME;
  }
  ESP_LOGD(TAG, "Output buffer expanded to %zu bytes", this->output_->get_max_size());
  return camera::ENCODER_ERROR_RETRY_FRAME;
}

void ESP32HardwareJPEGEncoder::dump_config() {
  ESP_LOGCONFIG(TAG,
                "ESP32 Hardware JPEG Encoder:\n"
                "  Quality: %u\n"
                "  Chroma subsampling: %s\n"
                "  Size: %zu\n"
                "  Expand: %zu",
                this->quality_, LOG_STR_ARG(chroma_subsampling_to_str(this->chroma_subsampling_)),
                this->output_->get_max_size(), this->buffer_expand_size_);
}

}  // namespace esphome::camera_encoder

#endif
