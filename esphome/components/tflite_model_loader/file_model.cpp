#include "file_model.h"

#ifdef USE_TFLITE_MODEL_FILESYSTEM
#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstring>

namespace esphome::tflite_model_loader {

ESPHOME_LOG_TAG(TAG, "tflite_model_loader");

// TFLite Micro casts into the model, whose buffers are aligned to 16 bytes.
static constexpr size_t MODEL_ALIGNMENT = 16;
static constexpr size_t READ_CHUNK_SIZE = 16 * 1024;

bool FileModel::read(const char *path, size_t model_size) {
  this->reset();
  FILE *file = fopen(path, "rb");
  if (file == nullptr) {
    ESP_LOGE(TAG, "Could not open %s: %s", path, strerror(errno));
    return false;
  }
  // The size comes from the build. Checked first, so another file is never read into the buffer.
  const auto size = static_cast<int32_t>(fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1);
  if (size < 0 || static_cast<size_t>(size) != model_size || fseek(file, 0, SEEK_SET) != 0) {
    ESP_LOGE(TAG, "%s holds %" PRId32 " bytes, the firmware was built for a model of %zu bytes", path, size,
             model_size);
    fclose(file);
    return false;
  }
  this->storage_ = RAMAllocator<uint8_t>().make_unique_array_for_overwrite(model_size + MODEL_ALIGNMENT - 1);
  if (!this->storage_) {
    ESP_LOGE(TAG, "Failed to allocate %zu bytes for the model", model_size);
    fclose(file);
    return false;
  }
  const auto address = reinterpret_cast<uintptr_t>(this->storage_.get());
  uint8_t *start = this->storage_.get() + (MODEL_ALIGNMENT - address % MODEL_ALIGNMENT) % MODEL_ALIGNMENT;
  // A slow card can take seconds for a whole model, so the watchdog is fed between chunks.
  size_t length = 0;
  while (length < model_size) {
    const size_t chunk = std::min(READ_CHUNK_SIZE, model_size - length);
    const size_t got = fread(start + length, 1, chunk, file);
    length += got;
    if (got != chunk)
      break;
    App.feed_wdt_if_watched();  // this may run on a worker, which must not feed the main loop's watchdog
  }
  fclose(file);
  if (length != model_size) {
    ESP_LOGE(TAG, "Failed to read %s (%zu of %zu bytes)", path, length, model_size);
    this->reset();
    return false;
  }
  this->data_ = start;
  return true;
}

}  // namespace esphome::tflite_model_loader

#endif  // USE_TFLITE_MODEL_FILESYSTEM
