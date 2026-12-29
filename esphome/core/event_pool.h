#pragma once

#if defined(USE_ESP32) || defined(USE_ZEPHYR) || defined(USE_LIBRETINY) || defined(USE_RP2) || defined(USE_HOST) || \
    defined(USE_ESP8266)

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <type_traits>
#include "esphome/core/helpers.h"
#include "esphome/core/lock_free_queue.h"
#include "esphome/core/word_access.h"

namespace esphome {

/// Where an EventPool keeps its free list slots and its objects.
enum class EventPoolStorage : uint8_t {
  /// Objects from RAMAllocator, free list slots inside the pool.
  EVENT_POOL_STORAGE_INLINE,
  /// Objects from RAMAllocator, free list slot array in 32-bit-only RAM or PSRAM (LockFreeQueue's HEAP_SLOTS).
  EVENT_POOL_STORAGE_WORD_ONLY_SLOTS,
  /// Slot array as above, objects from the word-only heap. Objects are zeroed a word at a time when first created and
  /// never constructed, destroyed or given release(): a reused object keeps what its last user stored, so set every
  /// field read. T must be trivial, whole words and word aligned, and the caller may touch an object only through
  /// word_load(), word_store() or word_copy().
  EVENT_POOL_STORAGE_WORD_ONLY,
};

// Event Pool - On-demand pool of objects to avoid heap fragmentation
// Events are allocated on first use and reused thereafter, growing to peak
// usage; warm() pre-creates every entry up front for malloc-free producers
// @tparam T The type of objects managed by the pool (must have a release() method, except in word-only storage)
// @tparam SIZE The maximum number of objects in the pool (1-254, limited by uint8_t and the +1 free-list slot)
//
// SIZING: When paired with a LockFreeQueue<T, Q_SIZE>, the pool SIZE should be
// Q_SIZE - 1 (the queue's actual capacity, since the ring buffer reserves one slot).
// This ensures allocate() returns nullptr before push() can fail, which:
//  - Prevents the allocate-succeeds-but-push-fails mismatch that permanently
//    leaks a pool slot (the element is never returned to the pool)
//  - Avoids needing release() on the producer path after a failed push(),
//    preserving the SPSC contract on the internal free list
// @tparam STORAGE See EventPoolStorage. With heap slots, check slots_allocated() (or warm()) before use, and do not use
// the pool from an interrupt that runs with the flash cache off, whatever RAM_FLAGS says.
// @tparam RAM_FLAGS RAMAllocator flags for the objects, not for the slot array; not used by
// EVENT_POOL_STORAGE_WORD_ONLY. Allow PSRAM only for a T without atomics, which the original ESP32 does not have there
// (the pool's own indices stay inside it), that no interrupt touches while the flash cache is off.
template<class T, uint8_t SIZE, EventPoolStorage STORAGE = EventPoolStorage::EVENT_POOL_STORAGE_INLINE,
         uint8_t RAM_FLAGS = RAMAllocator<T>::ALLOC_INTERNAL>
class EventPool {
  static constexpr bool HEAP_SLOTS = STORAGE != EventPoolStorage::EVENT_POOL_STORAGE_INLINE;
  static constexpr bool WORD_ONLY = STORAGE == EventPoolStorage::EVENT_POOL_STORAGE_WORD_ONLY;
  // The free list ring must hold all SIZE objects at once (a fully drained
  // pool), and LockFreeQueue reserves one slot — so it is sized SIZE + 1,
  // which caps SIZE at 254.
  static_assert(SIZE < 255, "EventPool SIZE must be at most 254");

 public:
  ~EventPool() {
    // Clean up any remaining events in the free list
    // IMPORTANT: This destructor assumes no concurrent access. The EventPool must not
    // be destroyed while any thread might still call allocate() or release().
    // In practice, this is typically ensured by destroying the pool only during
    // component shutdown when all producer/consumer threads have been stopped.
    T *event;
    RAMAllocator<T> allocator(RAM_FLAGS);
    while ((event = this->free_list_.pop()) != nullptr) {
      if constexpr (WORD_ONLY) {
        free(event);  // NOLINT(cppcoreguidelines-no-malloc)
      } else {
        // Call destructor
        event->~T();
        // Deallocate using RAMAllocator
        allocator.deallocate(event, 1);
      }
    }
  }

  // Allocate an event from the pool
  // Returns nullptr if pool is full
  T *allocate() {
    // Try to get from free list first
    T *event = this->free_list_.pop();
    if (event != nullptr)
      return event;
    // Need to create a new event
    return this->create_();
  }

  // Return an event to the pool for reuse
  void release(T *event) {
    if (event != nullptr) {
      // Clean up the event's allocated memory
      if constexpr (!WORD_ONLY)
        event->release();
      this->free_list_.push(event);
    }
  }

  // Pre-create every pool entry so allocate() is always a free-list pop
  // (for producers that must never malloc, e.g. IRQ-context handlers).
  // Call from setup(); on false the heap could not supply every entry and
  // the caller should mark_failed() — an incomplete warm puts malloc()
  // back on the producer path. Tops the pool up from any quiescent state
  // (entries that already exist are counted, not re-created); must not run
  // concurrently with allocate()/release().
  bool warm() {
    // NOLINTNEXTLINE(clang-analyzer-unix.Malloc) -- ownership transfers to the free list
    while (this->free_list_.created() < SIZE) {
      T *event = this->create_();
      if (event == nullptr)
        return false;
      this->free_list_.push(event);
    }
    return true;
  }

  /// False if the free list's heap slot array could not be allocated; the pool must not be used then.
  bool slots_allocated() const { return this->free_list_.slots_allocated(); }

 private:
  // Create and count one new object (shared by allocate() and warm()).
  // Returns nullptr at capacity or when the heap is exhausted.
  // Inlined, so allocate() stays one function
  ESPHOME_ALWAYS_INLINE T *create_() {
    const uint16_t created = this->free_list_.created();
    if (created >= SIZE) {
      // Pool is at capacity
      return nullptr;
    }
    if constexpr (HEAP_SLOTS) {
      // warm() would push into a missing free list
      if (!this->slots_allocated())
        return nullptr;
    }
    T *event;
    if constexpr (WORD_ONLY) {
      // Here rather than at class scope, so a pool of a forward-declared T still compiles in the other modes
      static_assert(std::is_trivial_v<T>, "word-only objects are never constructed or destroyed");
      static_assert(sizeof(T) % sizeof(uint32_t) == 0, "word-only objects are whole words");
      // A copy of one in ordinary RAM is moved with word_copy(), whose s32i/l32i fault at an unaligned address
      static_assert(alignof(T) >= alignof(uint32_t), "word-only objects are word aligned");
#ifdef USE_HOST
      // malloc() there, so a pointer member's 8-byte alignment on 64-bit hosts is fine
      static_assert(alignof(T) <= alignof(std::max_align_t), "malloc() alignment");
#else
      // The IRAM heaps, and some targets' malloc(), give word alignment only
      static_assert(alignof(T) <= alignof(uint32_t), "word_only_calloc() gives word alignment only");
#endif
      event = static_cast<T *>(word_only_calloc(sizeof(T) / sizeof(uint32_t)));
      if (event == nullptr)
        return nullptr;
    } else {
      RAMAllocator<T> allocator(RAM_FLAGS);
      event = allocator.allocate(1);
      if (event == nullptr) {
        // Memory allocation failed
        return nullptr;
      }
      // Placement new to construct the object
      new (event) T();
    }
    this->free_list_.set_created(created + 1);
    return event;
  }

  // SIZE + 1 slots so all SIZE objects fit when the pool is fully drained
  // (the ring reserves one slot); otherwise the last release() of a
  // completely returned pool would drop, permanently orphaning one object.
  // It therefore never drops one, so its drop count holds the number of objects created (high water mark).
  struct FreeList : LockFreeQueue<T, static_cast<uint8_t>(SIZE + 1), HEAP_SLOTS> {
    uint16_t created() const { return this->dropped_count_.load(std::memory_order_relaxed); }
    void set_created(uint16_t count) { this->dropped_count_.store(count, std::memory_order_relaxed); }
  };
  FreeList free_list_;  // Free events ready for reuse
};

}  // namespace esphome

#endif  // defined(USE_ESP32) || defined(USE_ZEPHYR) || defined(USE_LIBRETINY) || defined(USE_RP2) || defined(USE_HOST)
