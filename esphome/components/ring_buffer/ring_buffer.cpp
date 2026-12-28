#include "ring_buffer.h"

#ifdef USE_ESP32

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::ring_buffer {

ESPHOME_LOG_TAG(TAG, "ring_buffer");

RingBuffer::~RingBuffer() {
  // create() only builds the ring buffer once storage_ is allocated
  if (this->storage_ != nullptr) {
    const size_t size = this->capacity_();
    vRingbufferDelete(this->handle_());
    RAMAllocator<uint8_t> allocator;
    allocator.deallocate(this->storage_, size);
  }
}

std::unique_ptr<RingBuffer> RingBuffer::create(size_t len, MemoryPreference preference) {
  std::unique_ptr<RingBuffer> rb = make_unique<RingBuffer>();

  const uint8_t type = (preference == MemoryPreference::INTERNAL_FIRST) ? RAMAllocator<uint8_t>::PREFER_INTERNAL
                                                                        : RAMAllocator<uint8_t>::NONE;

  RAMAllocator<uint8_t> allocator(type);
  rb->storage_ = allocator.allocate(len);
  if (rb->storage_ == nullptr) {
    return nullptr;
  }

  // handle_() assumes the returned handle is &structure_; NULL means the arguments were rejected
  if (xRingbufferCreateStatic(len, RINGBUF_TYPE_BYTEBUF, rb->storage_, &rb->structure_) != rb->handle_()) {
    allocator.deallocate(rb->storage_, len);
    rb->storage_ = nullptr;
    return nullptr;
  }
  ESP_LOGD(TAG, "Created ring buffer with size %u", len);

  return rb;
}

void *RingBuffer::receive_acquire(size_t &length, size_t max_length, TickType_t ticks_to_wait) {
  length = 0;
  void *buffer_data = xRingbufferReceiveUpTo(this->handle_(), &length, ticks_to_wait, max_length);
  return buffer_data;
}

void RingBuffer::receive_release(void *item) { vRingbufferReturnItem(this->handle_(), item); }

size_t RingBuffer::read(void *data, size_t len, TickType_t ticks_to_wait) {
  size_t bytes_read = 0;

  void *buffer_data = xRingbufferReceiveUpTo(this->handle_(), &bytes_read, ticks_to_wait, len);

  if (buffer_data == nullptr) {
    return 0;
  }

  std::memcpy(data, buffer_data, bytes_read);

  vRingbufferReturnItem(this->handle_(), buffer_data);

  if (bytes_read < len) {
    // Data may have wrapped around, so read a second time to receive the remainder
    size_t follow_up_bytes_read = 0;
    size_t bytes_remaining = len - bytes_read;

    buffer_data = xRingbufferReceiveUpTo(this->handle_(), &follow_up_bytes_read, 0, bytes_remaining);

    if (buffer_data == nullptr) {
      return bytes_read;
    }

    std::memcpy((void *) ((uint8_t *) (data) + bytes_read), buffer_data, follow_up_bytes_read);

    vRingbufferReturnItem(this->handle_(), buffer_data);
    bytes_read += follow_up_bytes_read;
  }

  return bytes_read;
}

size_t RingBuffer::write(const void *data, size_t len) {
  size_t free = this->free();
  if (free < len) {
    // Free enough space in the ring buffer to fit the new data
    this->discard_bytes_(len - free);
  }
  return this->write_without_replacement(data, len, 0);
}

size_t RingBuffer::write_without_replacement(const void *data, size_t len, TickType_t ticks_to_wait,
                                             bool write_partial) {
  if (!write_partial)
    return xRingbufferSend(this->handle_(), data, len, ticks_to_wait) ? len : 0;

  const auto *bytes = static_cast<const uint8_t *>(data);
  // Most writes fit in one send, which gets the whole wait. ESP-IDF rejects a send larger than the buffer without
  // waiting, so only that case goes on to the chunks below.
  if (len <= MAX_SEND_CHUNK) {
    if (xRingbufferSend(this->handle_(), data, len, ticks_to_wait))
      return len;
    if (len <= this->capacity_())
      return this->send_what_fits_(bytes, len);
  }

  // ESP-IDF copies a send with interrupts off, so send at most MAX_SEND_CHUNK bytes at a time, and never more than
  // the capacity. Chunks are whole frames.
  const size_t alignment = this->write_alignment_;
  const size_t max_chunk = std::min(MAX_SEND_CHUNK, this->capacity_()) / alignment * alignment;
  // Not even one frame fits
  if (max_chunk == 0)
    return 0;
  const TickType_t start = xTaskGetTickCount();
  size_t written = 0;
  while (written < len) {
    const size_t chunk = std::min(len - written, max_chunk);
    // The chunks share one wait budget
    const TickType_t elapsed = xTaskGetTickCount() - start;
    const TickType_t remaining = elapsed < ticks_to_wait ? ticks_to_wait - elapsed : 0;
    if (!xRingbufferSend(this->handle_(), bytes + written, chunk, remaining)) {
      written += this->send_what_fits_(bytes + written, chunk);
      break;
    }
    written += chunk;
  }
  return written;
}

size_t RingBuffer::send_what_fits_(const uint8_t *data, size_t len) {
  const size_t alignment = this->write_alignment_;
  const size_t free = std::min(this->free(), len) / alignment * alignment;
  return free > 0 && xRingbufferSend(this->handle_(), data, free, 0) ? free : 0;
}

size_t RingBuffer::available() const {
  UBaseType_t ux_items_waiting = 0;
  vRingbufferGetInfo(this->handle_(), nullptr, nullptr, nullptr, nullptr, &ux_items_waiting);
  return ux_items_waiting;
}

size_t RingBuffer::free() const { return xRingbufferGetCurFreeSize(this->handle_()); }

BaseType_t RingBuffer::reset() {
  // Discards all the available data
  return this->discard_bytes_(this->available());
}

bool RingBuffer::discard_bytes_(size_t discard_bytes) {
  size_t bytes_read = 0;

  void *buffer_data = xRingbufferReceiveUpTo(this->handle_(), &bytes_read, 0, discard_bytes);
  if (buffer_data != nullptr)
    vRingbufferReturnItem(this->handle_(), buffer_data);

  if (bytes_read < discard_bytes) {
    size_t wrapped_bytes_read = 0;
    buffer_data = xRingbufferReceiveUpTo(this->handle_(), &wrapped_bytes_read, 0, discard_bytes - bytes_read);
    if (buffer_data != nullptr) {
      vRingbufferReturnItem(this->handle_(), buffer_data);
      bytes_read += wrapped_bytes_read;
    }
  }

  return (bytes_read == discard_bytes);
}

}  // namespace esphome::ring_buffer

#endif  // USE_ESP32
