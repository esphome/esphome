#include "http_model.h"

#ifdef USE_TFLITE_MODEL_DOWNLOAD
#include "esphome/core/log.h"

namespace esphome::tflite_model_loader {

ESPHOME_LOG_TAG(TAG, "tflite_model_loader");

static constexpr size_t READ_CHUNK_SIZE = 4096;

bool HttpModel::download(http_request::HttpRequestComponent *http_request, const char *url) {
  this->reset();
  auto container = http_request->get(url);
  if (container == nullptr) {
    ESP_LOGE(TAG, "Could not download " LOG_SECRET("%s"), url);
    return false;
  }
  const bool complete = this->read_(container.get(), http_request->get_timeout());
  container->end();
  if (!complete)
    this->reset();
  return complete;
}

bool HttpModel::read_(http_request::HttpContainer *container, uint32_t timeout_ms) {
  if (container->status_code != http_request::HTTP_STATUS_OK) {
    ESP_LOGE(TAG, "The server answered with status %d", container->status_code);
    return false;
  }
  const size_t size = container->content_length;
  if (size == 0) {
    ESP_LOGE(TAG, "The server did not send a Content-Length");
    return false;
  }
  // PSRAM or nothing: a model that spilled into internal RAM would starve Wi-Fi.
  uint8_t *start = this->buffer_.allocate(size, RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL));
  if (start == nullptr) {
    ESP_LOGE(TAG, "Failed to allocate %zu bytes of PSRAM for the model", size);
    return false;
  }
  const auto result = http_request::http_read_fully(container, start, size, READ_CHUNK_SIZE, timeout_ms);
  if (result.status != http_request::HttpReadStatus::OK || container->get_bytes_read() != size) {
    ESP_LOGE(TAG, "Received %zu of %zu bytes", container->get_bytes_read(), size);
    return false;
  }
  this->size_ = size;
  return true;
}

}  // namespace esphome::tflite_model_loader

#endif  // USE_TFLITE_MODEL_DOWNLOAD
