#pragma once

#include "esphome/core/defines.h"
#ifdef USE_API
#include "api_pb2.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"

#include <cstdint>
#include <cstring>
#include <limits>

namespace esphome::api {

// Generic batching mechanism for both state updates and entity info
struct DeferredBatch {
  // Sentinel value for unused aux_data_index
  static constexpr uint8_t AUX_DATA_UNUSED = std::numeric_limits<uint8_t>::max();

  struct BatchItem {
    EntityBase *entity;                       // 4 bytes - Entity pointer
    uint16_t message_type;                    // 2 bytes - Message type for protocol and dispatch
    uint8_t estimated_size;                   // 1 byte - Estimated message size (max 255 bytes)
    uint8_t aux_data_index{AUX_DATA_UNUSED};  // 1 byte - For events: index into entity's event_types
  };

  uint32_t batch_start_time{0};

  DeferredBatch() = default;
  ~DeferredBatch() { RAMAllocator<BatchItem>().deallocate(this->items_, this->capacity_); }
  DeferredBatch(const DeferredBatch &) = delete;
  DeferredBatch &operator=(const DeferredBatch &) = delete;

  // O(n) scan but optimized for RAM over performance
  bool __attribute__((always_inline)) contains(EntityBase *entity, uint16_t message_type) const {
    for (const auto &item : *this) {
      if (item.entity == entity && item.message_type == message_type)
        return true;
    }
    return false;
  }

  // Add item to the batch (with deduplication). False when the batch could not grow; the caller drops the connection.
  // always_inline: the dedup loop stays in schedule_message_'s body, as with std::vector (GCC -Os outlined it)
  bool __attribute__((always_inline)) add_item(EntityBase *entity, uint16_t message_type, uint8_t estimated_size,
                                               uint8_t aux_data_index = AUX_DATA_UNUSED) {
    // Skip deduplication for events - they are edge-triggered, every occurrence matters
#ifdef USE_EVENT
    if (message_type != EventResponse::MESSAGE_TYPE)
#endif
    {
      if (this->contains(entity, message_type))
        return true;  // Already queued
    }
    if (this->size_ == this->capacity_) [[unlikely]]
      return this->grow_and_add_(entity, message_type, estimated_size, aux_data_index);
    this->items_[this->size_++] = {entity, message_type, estimated_size, aux_data_index};
    return true;
  }
  // Add item to the front of the batch (for high priority messages like ping)
  bool add_item_front(EntityBase *entity, uint16_t message_type, uint8_t estimated_size) {
    if (this->size_ == this->capacity_ && !this->grow_())
      return false;
    // Shift rather than swap, so the queued items keep their order (two events of one entity must not swap)
    memmove(this->items_ + 1, this->items_, this->size_ * sizeof(BatchItem));
    this->items_[0] = {entity, message_type, estimated_size, AUX_DATA_UNUSED};
    this->size_++;
    return true;
  }

  // Clear all items
  void clear() {
    this->size_ = 0;
    this->batch_start_time = 0;
  }

  // Remove processed items from the front — noinline to keep memmove out of warm callers
  void remove_front(size_t count) __attribute__((noinline)) {
    this->size_ -= count;
    memmove(this->items_, this->items_ + count, this->size_ * sizeof(BatchItem));
  }

  bool empty() const { return this->size_ == 0; }
  size_t size() const { return this->size_; }
  const BatchItem &operator[](size_t index) const { return this->items_[index]; }
  const BatchItem *begin() const { return this->items_; }
  const BatchItem *end() const { return this->items_ + this->size_; }

  // Release the storage - only when empty, since a partly processed batch keeps its items
  void release_buffer() {
    if (this->size_ == 0) {
      RAMAllocator<BatchItem>().deallocate(this->items_, this->capacity_);
      this->items_ = nullptr;
      this->capacity_ = 0;
    }
  }

 protected:
  // No pre-allocation - log connections never use batching, and for
  // connections that do, the storage is released after initial sync anyway
  // The append's growth path, kept out of line like std::vector's, so add_item stays small enough to inline
  bool grow_and_add_(EntityBase *entity, uint16_t message_type, uint8_t estimated_size, uint8_t aux_data_index)
      __attribute__((noinline)) {
    if (!this->grow_())
      return false;
    this->items_[this->size_++] = {entity, message_type, estimated_size, aux_data_index};
    return true;
  }
  // RAMAllocator, as APIBuffer: it reports failure where a failed std::vector growth aborts (exceptions off)
  bool grow_() __attribute__((noinline)) {
    if (this->capacity_ > UINT16_MAX / 2)
      return false;
    const uint16_t capacity = this->capacity_ == 0 ? 4 : this->capacity_ * 2;
    BatchItem *items = RAMAllocator<BatchItem>().reallocate(this->items_, capacity);
    if (items == nullptr)
      return false;
    this->items_ = items;
    this->capacity_ = capacity;
    return true;
  }

  BatchItem *items_{nullptr};
  uint16_t size_{0};
  uint16_t capacity_{0};
};

}  // namespace esphome::api
#endif  // USE_API
