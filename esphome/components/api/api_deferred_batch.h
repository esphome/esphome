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
#ifdef USE_EVENT_DATA
  // Set on a queued event of an event with variables when a newer event replaced its values;
  // the type index then uses the lower 7 bits
  static constexpr uint8_t AUX_DATA_EVENT_STALE = 0x80;
#endif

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
  // Whether an item is already queued; events are never deduplicated, every occurrence matters
  bool is_queued(EntityBase *entity, uint16_t message_type) const {
#ifdef USE_EVENT
    if (message_type == EventResponse::MESSAGE_TYPE)
      return false;
#endif
    return this->contains(entity, message_type);
  }
  // Appends without growing; false when full
  bool try_append(EntityBase *entity, uint16_t message_type, uint8_t estimated_size, uint8_t aux_data_index) {
    if (this->size_ == this->capacity_) [[unlikely]]
      return false;
    this->items_[this->size_++] = {entity, message_type, estimated_size, aux_data_index};
    return true;
  }
  // The slow path when try_append() finds the batch full; false when the batch could not grow
  bool grow_and_append(EntityBase *entity, uint16_t message_type, uint8_t estimated_size, uint8_t aux_data_index) {
    return this->grow_() && this->try_append(entity, message_type, estimated_size, aux_data_index);
  }
#if defined(USE_EVENT) && defined(USE_EVENT_DATA)
  // What mark_events_stale() found of the entity in the batch
  enum class OlderEvents : uint8_t {
    OLDER_EVENTS_NONE,
    OLDER_EVENTS_QUEUED,       // they lost their values before, or the event has no variables
    OLDER_EVENTS_FIRST_STALE,  // they lost their values just now
  };
  // The values of the queued events of this entity now belong to a newer event, so with has_variables they
  // are marked stale. OLDER_EVENTS_FIRST_STALE lets a busy connection log once per backlog, not per event.
  OlderEvents mark_events_stale(EntityBase *entity, bool has_variables) {
    auto older = OlderEvents::OLDER_EVENTS_NONE;
    for (size_t i = this->size_; i-- > 0;) {  // newest first: behind a stale one all are stale
      auto &item = this->items_[i];
      if (item.entity != entity || item.message_type != EventResponse::MESSAGE_TYPE)
        continue;
      if (!has_variables || (item.aux_data_index & AUX_DATA_EVENT_STALE) != 0)
        return OlderEvents::OLDER_EVENTS_QUEUED;
      item.aux_data_index |= AUX_DATA_EVENT_STALE;
      older = OlderEvents::OLDER_EVENTS_FIRST_STALE;
    }
    return older;
  }
#endif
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

  // No pre-allocation - log connections never use batching, and for
  // connections that do, the storage is released after initial sync anyway
  BatchItem *items_{nullptr};
  uint16_t size_{0};
  uint16_t capacity_{0};
};

}  // namespace esphome::api
#endif  // USE_API
