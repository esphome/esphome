#include "png_decoder.h"
#ifdef USE_RUNTIME_IMAGE_PNG

#include "esphome/components/display/display_buffer.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>

ESPHOME_LOG_TAG(TAG, "image_decoder.png");

namespace esphome::runtime_image {

// Compressed bytes handed to pngle at a time
static constexpr size_t FEED_PIECE_SIZE = 64;

/**
 * @brief Callback method that will be called by the PNGLE engine when the basic
 * data of the image is received (i.e. width and height);
 *
 * @param pngle The PNGLE object, including the context data.
 * @param w The width of the image.
 * @param h The height of the image.
 */
static void init_callback(pngle_t *pngle, uint32_t w, uint32_t h) {
  PngDecoder *decoder = (PngDecoder *) pngle_get_user_data(pngle);
  decoder->set_size(w, h);
}

/**
 * @brief Callback method that will be called by the PNGLE engine when a chunk
 * of the image is decoded.
 *
 * @param pngle The PNGLE object, including the context data.
 * @param x The X coordinate to draw the rectangle on.
 * @param y The Y coordinate to draw the rectangle on.
 * @param w The width of the rectangle to draw.
 * @param h The height of the rectangle to draw.
 * @param rgba The color to paint the rectangle in.
 */
static void draw_callback(pngle_t *pngle, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint8_t rgba[4]) {
  PngDecoder *decoder = (PngDecoder *) pngle_get_user_data(pngle);
  Color color(rgba[0], rgba[1], rgba[2], rgba[3]);
  decoder->draw(x, y, w, h, color);

  // Feed watchdog periodically to avoid triggering during long decode operations.
  // Feed every 1024 pixels to balance efficiency and responsiveness.
  uint32_t pixels = w * h;
  decoder->increment_pixels_decoded(pixels);
  if ((decoder->get_pixels_decoded() % 1024) < pixels) {
    App.feed_wdt();
  }
}

static void done_callback(pngle_t *pngle) { static_cast<PngDecoder *>(pngle_get_user_data(pngle))->set_done(); }

PngDecoder::PngDecoder(RuntimeImage *image) : ImageDecoder(image, PNG) {
  {
    RAMAllocator<pngle_t> allocator;
    pngle_t *pngle = allocator.allocate(1, PNGLE_T_SIZE);
    if (!pngle) {
      ESP_LOGE(TAG, "Failed to allocate memory for PNGLE engine!");
      return;
    }
    memset(pngle, 0, PNGLE_T_SIZE);
    this->pngle_ = pngle;
    pngle_reset(this->pngle_);
  }
}

PngDecoder::~PngDecoder() {
  if (this->pngle_) {
    pngle_reset(this->pngle_);
    RAMAllocator<pngle_t> allocator;
    allocator.deallocate(this->pngle_, PNGLE_T_SIZE);
  }
}

int PngDecoder::prepare(size_t expected_size) {
  // Check before the base prepare() so a failure never leaves an active session
  if (!this->pngle_) {
    ESP_LOGE(TAG, "PNG decoder engine not initialized!");
    return DECODE_ERROR_OUT_OF_MEMORY;
  }
  ImageDecoder::prepare(expected_size);
  pngle_set_user_data(this->pngle_, this);
  pngle_set_init_callback(this->pngle_, init_callback);
  pngle_set_draw_callback(this->pngle_, draw_callback);
  pngle_set_done_callback(this->pngle_, done_callback);
  return 0;
}

int HOT PngDecoder::decode(uint8_t *buffer, size_t size) {
  if (!this->pngle_) {
    ESP_LOGE(TAG, "PNG decoder engine not initialized!");
    return DECODE_ERROR_OUT_OF_MEMORY;
  }
  // PNG can be decoded progressively, but wait for a reasonable chunk
  if (size < 256 && this->expected_size_ > 0 && size < this->expected_size_ - this->decoded_bytes_) {
    ESP_LOGD(TAG, "Waiting for more data");
    return 0;
  }
  // A few compressed bytes can hold many rows of pixels, so feed small pieces and stop once the call has run for
  // DECODE_TIME_LIMIT_MS; the caller passes the rest again later
  const uint32_t start = millis();
  size_t total = 0;
  while (total < size) {
    const size_t piece = std::min(FEED_PIECE_SIZE, size - total);
    const int fed = pngle_feed(this->pngle_, buffer + total, piece);
    if (fed < 0) {
      ESP_LOGE(TAG, "Error decoding image: %s", pngle_error(this->pngle_));
      return DECODE_ERROR_INTERNAL_DECODER_ERROR;
    }
    if (!this->size_valid_)
      return DECODE_ERROR_OUT_OF_MEMORY;
    this->decoded_bytes_ += fed;
    total += fed;
    // pngle takes less than the piece when a chunk header or CRC runs past its end; that is no reason to stop
    if (fed == 0 || millis() - start >= DECODE_TIME_LIMIT_MS)
      break;
  }
  return total;
}

}  // namespace esphome::runtime_image

#endif  // USE_RUNTIME_IMAGE_PNG
