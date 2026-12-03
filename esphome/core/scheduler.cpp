#include "scheduler.h"

#include "application.h"
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#include <algorithm>
#include <cinttypes>
#include <cstring>
#ifdef ESPHOME_DEBUG_SCHEDULER
#include <ranges>
#endif
#if defined(USE_RP2) && (defined(USE_WIFI) || defined(USE_ETHERNET))
#include <hardware/sync.h>
#endif

namespace esphome {

ESPHOME_LOG_TAG(TAG, "scheduler");
#ifdef ESPHOME_DEBUG_SCHEDULER
const char *const SCHEDULER_LOG_TAG = TAG;
#endif

#if defined(USE_RP2) && (defined(USE_WIFI) || defined(USE_ETHERNET))
// lwIP callbacks add and cancel items from a low-priority IRQ on RP2, where lock_ is an empty Mutex: hold interrupts
// off instead. Not the lwIP lock: each release re-arms arduino-pico's 20 ms Ethernet poll, starving reception.
class SchedulerLockGuard {
 public:
  explicit SchedulerLockGuard(Mutex & /*mutex*/) : state_(save_and_disable_interrupts()) {}
  ~SchedulerLockGuard() { restore_interrupts(this->state_); }

 private:
  uint32_t state_;
};
#else
using SchedulerLockGuard = LockGuard;
#endif

// Maximum number of logically deleted (cancelled) items before forcing cleanup.
// Empirically chosen to balance cleanup overhead against tombstone accumulation in items_.
static constexpr uint32_t MAX_LOGICALLY_DELETED_ITEMS = 5;
// max delay to start an interval sequence
static constexpr uint32_t MAX_INTERVAL_DELAY = 5000;

#if defined(ESPHOME_LOG_HAS_VERBOSE) || defined(ESPHOME_DEBUG_SCHEDULER)
// Helper struct for formatting scheduler item names consistently in logs
// Uses a stack buffer to avoid heap allocation
// Uses ESPHOME_snprintf_P/ESPHOME_PSTR for ESP8266 to keep format strings in flash
struct SchedulerNameLog {
  // Sized for the widest formatted output: "self:0x" + 16 hex digits (64-bit pointer) + nul.
  // Also covers "id:4294967295", "hash:0xFFFFFFFF", "iid:4294967295", "(null)".
  char buffer[28];

  // Format a scheduler item name for logging
  // Returns pointer to formatted string (the static name or internal buffer)
  const char *format(Scheduler::NameType name_type, uintptr_t key) {
    using NameType = Scheduler::NameType;
    const char *static_name = reinterpret_cast<const char *>(key);  // NOLINT(performance-no-int-to-ptr)
    const auto hash_or_id = static_cast<uint32_t>(key);
    if (name_type == NameType::STATIC_STRING) {
      if (static_name)
        return static_name;
      // Copy "(null)" to buffer to keep it in flash on ESP8266
      ESPHOME_strncpy_P(buffer, ESPHOME_PSTR("(null)"), sizeof(buffer));
      return buffer;
    } else if (name_type == NameType::HASHED_STRING) {
      ESPHOME_snprintf_P(buffer, sizeof(buffer), ESPHOME_PSTR("hash:0x%08" PRIX32), hash_or_id);
      return buffer;
    } else if (name_type == NameType::NUMERIC_ID) {
      ESPHOME_snprintf_P(buffer, sizeof(buffer), ESPHOME_PSTR("id:%" PRIu32), hash_or_id);
      return buffer;
    } else if (name_type == NameType::NUMERIC_ID_INTERNAL) {
      ESPHOME_snprintf_P(buffer, sizeof(buffer), ESPHOME_PSTR("iid:%" PRIu32), hash_or_id);
      return buffer;
    } else {  // SELF_POINTER
      ESPHOME_snprintf_P(buffer, sizeof(buffer), ESPHOME_PSTR("self:%p"),
                         reinterpret_cast<void *>(key));  // NOLINT(performance-no-int-to-ptr)
      return buffer;
    }
  }
};
#endif

// Uncomment to debug scheduler
// #define ESPHOME_DEBUG_SCHEDULER

#ifdef ESPHOME_DEBUG_SCHEDULER
// Helper to validate that a pointer looks like it's in static memory; `text` is a copy of the name for the log
static void validate_static_string(const char *name, const char *text) {
  if (name == nullptr)
    return;

  // This is a heuristic check - stack and heap pointers are typically
  // much higher in memory than static data
  uintptr_t addr = reinterpret_cast<uintptr_t>(name);

  // Create a stack variable to compare against
  int stack_var;
  uintptr_t stack_addr = reinterpret_cast<uintptr_t>(&stack_var);

  // If the string pointer is near our stack variable, it's likely on the stack
  // Using 8KB range as ESP32 main task stack is typically 8192 bytes
  if (addr > (stack_addr - 0x2000) && addr < (stack_addr + 0x2000)) {
    ESP_LOGW(TAG,
             "WARNING: Scheduler name '%s' at %p appears to be on the stack - this is unsafe!\n"
             "         Stack reference at %p",
             text, name, &stack_var);
  }

  // Also check if it might be on the heap by seeing if it's in a very different range
  // This is platform-specific but generally heap is allocated far from static memory
  static const char *static_str = "test";
  uintptr_t static_addr = reinterpret_cast<uintptr_t>(static_str);

  // If the address is very far from known static memory, it might be heap
  if (addr > static_addr + 0x100000 || (static_addr > 0x100000 && addr < static_addr - 0x100000)) {
    ESP_LOGW(TAG, "WARNING: Scheduler name '%s' at %p might be on heap (static ref at %p)", text, name, static_str);
  }
}
#endif /* ESPHOME_DEBUG_SCHEDULER */

// A note on locking: the `lock_` lock protects the `items_` and `to_add_` containers. It must be taken when writing to
// them (i.e. when adding/removing items, but not when changing items). As items are only deleted from the loop task,
// iterating over them from the loop task is fine; but iterating from any other context requires the lock to be held to
// avoid the main thread modifying the list while it is being accessed.

// Calculate random offset for interval timers
// Extracted from set_timer_common_ to reduce code size - only needed for intervals, not timeouts
uint32_t Scheduler::calculate_interval_offset_(uint32_t delay) {
  uint32_t max_offset = std::min(delay / 2, MAX_INTERVAL_DELAY);
  // Multiply-and-shift: uniform random in [0, max_offset) without floating point
  return static_cast<uint32_t>((static_cast<uint64_t>(random_uint32()) * max_offset) >> 32);
}

// Common implementation for both timeout and interval
void HOT Scheduler::set_timer_common_(const void *owner, SchedulerItem::Type type, NameType name_type, uintptr_t key,
                                      uint32_t delay, SchedulerCallback &&func, bool skip_cancel) {
  if (delay == SCHEDULER_DONT_RUN) {
    // Still need to cancel existing timer if we have a name/id
    if (!skip_cancel) {
      SchedulerLockGuard guard{this->lock_};
      this->cancel_item_locked_(owner, name_type, key, type, /* find_first= */ true);
    }
    // Freed after the cancel, so a capture's destructor that reschedules this key is not cancelled
    func.release_();
    return;
  }

  // An interval of 0 means "fire every tick forever," which is misuse: the
  // item would always be due, causing Scheduler::call() to spin and starve
  // the main loop (WDT reset in the field). Coerce to 1ms so existing code
  // using update_interval=0ms as a pseudo-loop() continues to work at ~1kHz,
  // and warn so authors can migrate to HighFrequencyLoopRequester which is
  // the intended mechanism for running fast in the main loop. Zero-delay
  // timeouts (defer) remain legitimate one-shots and are not affected.
  if (type == SchedulerItem::INTERVAL && delay == 0) [[unlikely]] {
    // An interval's owner is a Component or null: only DelayAction passes a source, and only for timeouts
    ESP_LOGE(
        TAG, "[%s] set_interval(0) would spin main loop - coercing to 1ms (use HighFrequencyLoopRequester)",
        owner ? LOG_STR_ARG(static_cast<const Component *>(owner)->get_component_log_str()) : LOG_STR_LITERAL("?"));
    delay = 1;
  }

  uint32_t offset = 0;
#ifdef ESPHOME_DEBUG_SCHEDULER
  DebugTimerLog debug_log;
#endif
  // Take lock early to protect scheduler_item_pool_head_ access
  {
    SchedulerLockGuard guard{this->lock_};

    // Create and populate the scheduler item
#ifdef ESPHOME_DEBUG_SCHEDULER
    debug_log.pool_size = this->scheduler_item_pool_size_;
#endif
    SchedulerItem *item = this->get_item_from_pool_locked_();
    item->owner = owner;
    item->name_key_ = key;
    item->name_type_ = name_type;
    item->type = type;
    item->callback.take_(func);
    // Reset remove flag - recycled items may have been cancelled (remove=true) in previous use
    this->set_item_removed_(item, false);

    // Determine target container: defer_queue_ for deferred items, to_add_ for everything else.
    // Using a pointer lets both paths share the cancel + push_back epilogue.
    auto *target = &this->to_add_;

#ifndef ESPHOME_THREAD_SINGLE
    // Special handling for defer() (delay = 0, type = TIMEOUT)
    // Single-core platforms don't need thread-safe defer handling
    if (delay == 0 && type == SchedulerItem::TIMEOUT) {
      // Put in defer queue for guaranteed FIFO execution
      target = &this->defer_queue_;
    } else
#endif /* not ESPHOME_THREAD_SINGLE */
    {
      // Only non-defer items need a timestamp for scheduling
      const uint64_t now_64 = millis_64();

      // Type-specific setup
      if (type == SchedulerItem::INTERVAL) {
        item->interval = delay;
        // first execution happens immediately after a random smallish offset
        offset = this->calculate_interval_offset_(delay);
        item->set_next_execution(now_64 + offset);
      } else {
        item->interval = 0;
        item->set_next_execution(now_64 + delay);
      }

#ifdef ESPHOME_DEBUG_SCHEDULER
      debug_log.source = item->get_source();
      // Copied now: a name only has to outlive the item, which the main loop can recycle once the lock is released
      if (name_type == NameType::STATIC_STRING && key != 0) {
        strncpy(debug_log.name, reinterpret_cast<const char *>(key),  // NOLINT(performance-no-int-to-ptr)
                sizeof(debug_log.name) - 1);
        debug_log.name[sizeof(debug_log.name) - 1] = '\0';
      }
#endif /* ESPHOME_DEBUG_SCHEDULER */
    }

    // Common epilogue: atomic cancel-and-add (unless skip_cancel is true or anonymous)
    // Anonymous items (STATIC_STRING with nullptr) can never match anything, so skip the scan.
    if (!skip_cancel && (name_type != NameType::STATIC_STRING || key != 0)) {
      this->cancel_item_locked_(owner, name_type, key, type, /* find_first= */ true);
    }
    target->push_back(item);
    if (target == &this->to_add_) {
      this->to_add_count_increment_locked_();
    }
#ifndef ESPHOME_THREAD_SINGLE
    else {
      this->defer_count_increment_locked_();
    }
#endif
  }
#ifdef ESPHOME_DEBUG_SCHEDULER
  this->debug_log_timer_(debug_log, type, name_type, key, delay, offset);
#endif
#ifdef ESPHOME_LOG_HAS_VERBOSE
  // Logged after releasing the lock: a logger on_message automation can call back into the scheduler.
  if (type == SchedulerItem::INTERVAL) {
    SchedulerNameLog name_log;
    ESP_LOGV(TAG, "Scheduler interval for %s is %" PRIu32 "ms, offset %" PRIu32 "ms", name_log.format(name_type, key),
             delay, offset);
  }
#endif
  // A background insertion may shorten a sleep whose deadline was already computed.
  if (!is_main_loop_thread()) [[unlikely]]
    wake_scheduler_threadsafe();
}

void HOT Scheduler::set_timeout(Component *component, const char *name, uint32_t timeout, SchedulerCallback &&func) {
  this->set_timer_common_(component, SchedulerItem::TIMEOUT, NameType::STATIC_STRING, name_key(name), timeout,
                          std::move(func));
}

void HOT Scheduler::set_timeout(Component *component, uint32_t id, uint32_t timeout, SchedulerCallback &&func) {
  this->set_timer_common_(component, SchedulerItem::TIMEOUT, NameType::NUMERIC_ID, id, timeout, std::move(func));
}
bool HOT Scheduler::cancel_timeout(Component *component, const char *name) {
  return this->cancel_item_(component, NameType::STATIC_STRING, name_key(name), SchedulerItem::TIMEOUT);
}
bool HOT Scheduler::cancel_timeout(Component *component, uint32_t id) {
  return this->cancel_item_(component, NameType::NUMERIC_ID, id, SchedulerItem::TIMEOUT);
}
void HOT Scheduler::set_interval(Component *component, const char *name, uint32_t interval, SchedulerCallback &&func) {
  this->set_timer_common_(component, SchedulerItem::INTERVAL, NameType::STATIC_STRING, name_key(name), interval,
                          std::move(func));
}
void HOT Scheduler::set_interval(Component *component, uint32_t id, uint32_t interval, SchedulerCallback &&func) {
  this->set_timer_common_(component, SchedulerItem::INTERVAL, NameType::NUMERIC_ID, id, interval, std::move(func));
}
bool HOT Scheduler::cancel_interval(Component *component, const char *name) {
  return this->cancel_item_(component, NameType::STATIC_STRING, name_key(name), SchedulerItem::INTERVAL);
}
bool HOT Scheduler::cancel_interval(Component *component, uint32_t id) {
  return this->cancel_item_(component, NameType::NUMERIC_ID, id, SchedulerItem::INTERVAL);
}

// Self-keyed scheduler API. The cancellation key is `self` (typically the caller's `this`),
// stored as the name key and matched by pointer equality. No Component pointer is stored, so
// is_failed() skip and component-based log attribution don't apply.
void HOT Scheduler::set_timeout(const void *self, uint32_t timeout, SchedulerCallback &&func) {
  this->set_timer_common_(nullptr, SchedulerItem::TIMEOUT, NameType::SELF_POINTER, name_key(self), timeout,
                          std::move(func));
}
void HOT Scheduler::set_interval(const void *self, uint32_t interval, SchedulerCallback &&func) {
  this->set_timer_common_(nullptr, SchedulerItem::INTERVAL, NameType::SELF_POINTER, name_key(self), interval,
                          std::move(func));
}
bool HOT Scheduler::cancel_timeout(const void *self) {
  return this->cancel_item_(nullptr, NameType::SELF_POINTER, name_key(self), SchedulerItem::TIMEOUT);
}
bool HOT Scheduler::cancel_interval(const void *self) {
  return this->cancel_item_(nullptr, NameType::SELF_POINTER, name_key(self), SchedulerItem::INTERVAL);
}

optional<uint32_t> HOT Scheduler::next_schedule_in(uint32_t now) {
  // IMPORTANT: This method should only be called from the main thread (loop task).
  // Accesses items_[0] and the fast-path empty checks without holding a lock, which
  // is only safe from the main thread. Other threads must not call this method.
  //
  // Note: cleanup_() is only invoked on the items_[0] path below. The early returns
  // skip it because they don't read items_[0], and Scheduler::call() at the top of
  // every loop iteration already performs its own cleanup before the next sleep-
  // duration computation happens.

#ifndef ESPHOME_THREAD_SINGLE
  // defer() items live in a separate queue that is drained at the top of every
  // loop tick via process_defer_queue_(). If any are pending, the next loop
  // iteration has work to do right now -- don't let the caller sleep.
  if (!this->defer_empty_())
    return 0;
#else
  // On single-threaded builds, defer() routes through set_timeout(..., 0) which
  // stages in to_add_. process_to_add() runs at the top of every scheduler.call(),
  // so anything in to_add_ becomes runnable on the next iteration; don't sleep.
  if (!this->to_add_empty_())
    return 0;
#endif

  // If no items, return empty optional
  if (!this->cleanup_())
    return {};

  SchedulerItem *item = this->items_[0];
  const auto now_64 = this->millis_64_from_(now);
  const uint64_t next_exec = item->get_next_execution();
  if (next_exec < now_64)
    return 0;
  return next_exec - now_64;
}

void Scheduler::full_cleanup_removed_items_() {
  // We hold the lock for the entire cleanup operation because:
  // 1. We're rebuilding the entire items_ list, so we need exclusive access throughout
  // 2. Other threads must see either the old state or the new state, not intermediate states
  // 3. The operation is already expensive (O(n)), so lock overhead is negligible
  // 4. No operations inside can block or take other locks, so no deadlock risk
  {
    SchedulerLockGuard guard{this->lock_};

    // Compact in-place: move valid items forward, recycle removed ones
    size_t write = 0;
    for (size_t read = 0; read < this->items_.size(); ++read) {
      if (!is_item_removed_locked_(this->items_[read])) {
        if (write != read) {
          this->items_[write] = this->items_[read];
        }
        ++write;
      } else {
        this->recycle_item_main_loop_(this->items_[read]);
      }
    }
    this->items_.erase(this->items_.begin() + write, this->items_.end());
    // Rebuild the heap structure since items are no longer in heap order
    std::make_heap(this->items_.begin(), this->items_.end(), SchedulerItem::Cmp{});
    this->to_remove_clear_locked_();
  }
  this->debug_log_recycled_();
}

#ifndef ESPHOME_THREAD_SINGLE
void HOT Scheduler::process_defer_queue_slow_path_(uint32_t &now) {
  // Process defer queue to guarantee FIFO execution order for deferred items.
  // Previously, defer() used the heap which gave undefined order for equal timestamps,
  // causing race conditions on multi-core systems (ESP32, BK7200).
  // With the defer queue:
  // - Deferred items (delay=0) go directly to defer_queue_ in set_timer_common_
  // - Items execute in exact order they were deferred (FIFO guarantee)
  // - No deferred items exist in to_add_, so processing order doesn't affect correctness
  // Single-core platforms don't use this queue and fall back to the heap-based approach.
  //
  // Note: Items cancelled via cancel_item_locked_() are marked with remove=true but still
  // processed here. They are skipped during execution by should_skip_item_().
  // This is intentional - no memory leak occurs.
  //
  // We use an index (front) to track the read position instead of calling
  // erase() on every pop, which would be O(n). The queue is processed once per loop -
  // any items added during processing are left for the next loop iteration.

  // Merge lock acquisitions: instead of separate locks for move-out and recycle (2N+1 total),
  // recycle each item after re-acquiring the lock for the next iteration (N+1 total).
  // The lock is held across: recycle → loop condition → move-out, then released for execution.
  SchedulerItem *item;

  this->lock_.lock();
  // Reset counter and snapshot queue end under lock
  this->defer_count_clear_locked_();
  const size_t defer_queue_end = this->defer_queue_.size();
  size_t front = 0;
  while (front < defer_queue_end) {
    // Take ownership of the item, leaving nullptr in the vector slot.
    // This is safe because:
    // 1. The vector is only cleaned up by cleanup_defer_queue_locked_() at the end of this function
    // 2. Any code iterating defer_queue_ MUST check for nullptr items (see mark_matching_items_removed_locked_)
    // 3. The lock protects concurrent access, but the nullptr remains until cleanup
    item = this->defer_queue_[front];
    this->defer_queue_[front] = nullptr;
    front++;
    this->lock_.unlock();
    this->debug_log_recycled_();

    // Execute callback without holding lock to prevent deadlocks
    // if the callback tries to call defer() again
    if (!this->should_skip_item_(item)) {
      now = this->execute_item_(item, now);
    }

    this->lock_.lock();
    this->recycle_item_main_loop_(item);
  }
  // Clean up the queue (lock already held from last recycle or initial acquisition)
  this->cleanup_defer_queue_locked_(front);
  this->lock_.unlock();
  this->debug_log_recycled_();
}
#endif /* not ESPHOME_THREAD_SINGLE */

uint32_t HOT Scheduler::call(uint32_t now) {
#ifndef ESPHOME_THREAD_SINGLE
  this->process_defer_queue_(now);
#endif /* not ESPHOME_THREAD_SINGLE */

  // Extend the caller's 32-bit timestamp to 64-bit for scheduler operations
  const auto now_64 = this->millis_64_from_(now);
  this->process_to_add();

  // Track if any items were added to to_add_ during callbacks
  bool has_added_items = false;

#ifdef ESPHOME_DEBUG_SCHEDULER
  static uint64_t last_print = 0;

  if (now_64 - last_print > 2000) {
    last_print = now_64;
    ESP_LOGD(TAG, "Items: count=%zu, pool=%zu, now=%" PRIu64, this->items_.size(), this->scheduler_item_pool_size_,
             now_64);
    // Cleanup before debug output
    this->cleanup_();
    // Snapshot every logged field under the lock and log only the snapshot: the items stay in items_ so
    // other threads can still cancel them. Only the main loop (here) recycles heap items, so a cancel
    // during logging just marks them. Sorting happens after the lock (RP2's guard masks interrupts).
    // Reused across dumps; only the main loop resizes items_, so the reservation holds under the lock
    auto &entries = this->debug_dump_entries_;
    entries.clear();
    entries.reserve(this->items_.size());
    {
      SchedulerLockGuard guard{this->lock_};
      for (SchedulerItem *item : this->items_) {
        entries.push_back({item->get_next_execution(), item->name_key_, item->get_type_str(), item->get_source(),
                           item->interval, item->get_name_type(), this->is_item_removed_locked_(item)});
      }
    }
    // entries holds items_'s heap layout; replay its pops with SchedulerItem::Cmp's ordering so equal deadlines
    // come out in the same order as popping items_ itself. Popped entries collect at the back, last first.
    for (auto end = entries.end(); end != entries.begin(); --end) {
      std::pop_heap(entries.begin(), end,
                    [](const DumpEntry &a, const DumpEntry &b) { return a.next_execution > b.next_execution; });
    }
    for (const DumpEntry &entry : std::ranges::reverse_view(entries)) {
      SchedulerNameLog name_log;
      ESP_LOGD(TAG, "  %s '%s/%s' interval=%" PRIu32 " next_execution in %" PRId64 "ms at %" PRIu64 "%s",
               LOG_STR_ARG(entry.type_str), LOG_STR_ARG(entry.source), name_log.format(entry.name_type, entry.name_key),
               entry.interval, (int64_t) (entry.next_execution - now_64), entry.next_execution,
               entry.cancelled ? LOG_STR_LITERAL(" [CANCELLED]") : LOG_STR_LITERAL(""));
    }
    ESP_LOGD(TAG, "\n");
  }
#endif /* ESPHOME_DEBUG_SCHEDULER */

  // Cleanup removed items before processing
  // First try to clean items from the top of the heap (fast path)
  this->cleanup_();

  // If we still have too many cancelled items, do a full cleanup
  // This only happens if cancelled items are stuck in the middle/bottom of the heap
  if (this->to_remove_count_() >= MAX_LOGICALLY_DELETED_ITEMS) {
    this->full_cleanup_removed_items_();
  }
  // IMPORTANT: This loop uses index-based access (items_[0]), NOT iterators.
  // This is intentional — fired intervals are pushed back into items_ via
  // push_back() + push_heap() below, which may reallocate the vector's storage.
  // Index-based access is safe across reallocations because we re-read items_[0]
  // at the top of each iteration. Do NOT convert this to a range-based for loop
  // or iterator-based loop, as that would break when items are added.
  while (!this->items_.empty()) {
    // Don't copy-by value yet
    SchedulerItem *item = this->items_[0];
    if (item->get_next_execution() > now_64) {
      // Not reached timeout yet, done for this call
      break;
    }
    this->debug_log_recycled_();
    // Check if item is marked for removal
    // This handles two cases:
    // 1. Item was marked for removal after cleanup_() but before we got here
    // 2. Item is marked for removal but wasn't at the front of the heap during cleanup_()
#ifdef ESPHOME_THREAD_MULTI_NO_ATOMICS
    // Multi-threaded platforms without atomics: must take lock to safely read remove flag
    {
      SchedulerLockGuard guard{this->lock_};
      if (is_item_removed_locked_(item)) {
        this->recycle_item_main_loop_(this->pop_raw_locked_());
        this->to_remove_decrement_locked_();
        continue;
      }
    }
#else
    // Single-threaded or multi-threaded with atomics: can check without lock
    if (is_item_removed_(item)) {
      SchedulerLockGuard guard{this->lock_};
      this->recycle_item_main_loop_(this->pop_raw_locked_());
      this->to_remove_decrement_locked_();
      continue;
    }
#endif

    // Don't run on failed components (is_item_failed_ exempts SELF_POINTER delays).
    if (this->is_item_failed_(item)) {
      SchedulerLockGuard guard{this->lock_};
      this->recycle_item_main_loop_(this->pop_raw_locked_());
      continue;
    }

#ifdef ESPHOME_DEBUG_SCHEDULER
    {
      SchedulerNameLog name_log;
      ESP_LOGV(TAG, "Running %s '%s/%s' with interval=%" PRIu32 " next_execution=%" PRIu64 " (now=%" PRIu64 ")",
               LOG_STR_ARG(item->get_type_str()), LOG_STR_ARG(item->get_source()),
               name_log.format(item->get_name_type(), item->name_key_), item->interval, item->get_next_execution(),
               now_64);
    }
#endif /* ESPHOME_DEBUG_SCHEDULER */

    // Warning: During callback(), a lot of stuff can happen, including:
    //  - timeouts/intervals get added, potentially invalidating vector pointers
    //  - timeouts/intervals get cancelled
    now = this->execute_item_(item, now);

    SchedulerLockGuard guard{this->lock_};

    // Only pop after function call, this ensures we were reachable
    // during the function call and know if we were cancelled.
    SchedulerItem *executed_item = this->pop_raw_locked_();

    if (this->is_item_removed_locked_(executed_item)) {
      // We were removed/cancelled in the function call, recycle and continue
      this->to_remove_decrement_locked_();
      this->recycle_item_main_loop_(executed_item);
      has_added_items |= !this->to_add_.empty();
      continue;
    }

    if (executed_item->type == SchedulerItem::INTERVAL) {
      executed_item->set_next_execution(now_64 + executed_item->interval);
      // Push directly back into the heap instead of routing through to_add_.
      // This is safe because:
      // 1. We're on the main loop and already hold the lock
      // 2. The item was already popped from items_ via pop_raw_locked_() above
      // 3. The while loop uses index-based access (items_[0]), not iterators,
      //    so push_back() reallocation cannot invalidate our iteration
      // 4. push_heap() restores the heap invariant before the next iteration
      //    peeks at items_[0]
      // This avoids the to_add_ detour and the overhead of
      // process_to_add_slow_path_() (lock acquisition, vector iteration, clear).
      this->items_.push_back(executed_item);
      std::push_heap(this->items_.begin(), this->items_.end(), SchedulerItem::Cmp{});
    } else {
      // Timeout completed - recycle it
      this->recycle_item_main_loop_(executed_item);
    }

    has_added_items |= !this->to_add_.empty();
  }
#ifdef ESPHOME_DEBUG_SCHEDULER
  this->debug_log_recycled_();
#endif

  if (has_added_items) {
    this->process_to_add();
  }

#ifdef ESPHOME_DEBUG_SCHEDULER
  // Verify no items were leaked during this call() cycle.
  // All items must be in items_, to_add_, defer_queue_, or the pool.
  // Safe to check here because:
  // - process_defer_queue_ has already run its cleanup_defer_queue_locked_(),
  //   so defer_queue_ contains no nullptr slots inflating the count.
  // - The while loop above has finished, so no items are held in local variables;
  //   every item has been returned to a container (items_, to_add_, or pool).
  // Lock needed to get a consistent snapshot of all containers.
  {
    SchedulerLockGuard guard{this->lock_};
    this->debug_verify_no_leak_();
  }
#endif
  // execute_item_() advances `now` as items fire; return it so the caller
  // stays monotonic with last_wdt_feed_.
  return now;
}
void HOT Scheduler::process_to_add_slow_path_() {
  {
    SchedulerLockGuard guard{this->lock_};
    for (auto *it : this->to_add_) {
      if (is_item_removed_locked_(it)) {
        // Recycle cancelled items
        this->recycle_item_main_loop_(it);
        continue;
      }

      this->items_.push_back(it);
      std::push_heap(this->items_.begin(), this->items_.end(), SchedulerItem::Cmp{});
    }
    this->to_add_.clear();
    this->to_add_count_clear_locked_();
  }
  this->debug_log_recycled_();
}
bool HOT Scheduler::cleanup_slow_path_() {
  // We must hold the lock for the entire cleanup operation because:
  // 1. We're modifying items_ (via pop_raw_locked_) which requires exclusive access
  // 2. We're decrementing to_remove_ which is also modified by other threads
  //    (though all modifications are already under lock)
  // 3. Other threads read items_ when searching for items to cancel in cancel_item_locked_()
  // 4. We need a consistent view of items_ and to_remove_ throughout the operation
  // Without the lock, we could access items_ while another thread is reading it,
  // leading to race conditions
  bool has_items;
  {
    SchedulerLockGuard guard{this->lock_};
    while (!this->items_.empty()) {
      SchedulerItem *item = this->items_[0];
      if (!this->is_item_removed_locked_(item))
        break;
      this->to_remove_decrement_locked_();
      this->recycle_item_main_loop_(this->pop_raw_locked_());
    }
    has_items = !this->items_.empty();
  }
  this->debug_log_recycled_();
  return has_items;
}
Scheduler::SchedulerItem *HOT Scheduler::pop_raw_locked_() {
  std::pop_heap(this->items_.begin(), this->items_.end(), SchedulerItem::Cmp{});

  SchedulerItem *item = this->items_.back();
  this->items_.pop_back();
  return item;
}

// Helper to execute a scheduler item
uint32_t HOT Scheduler::execute_item_(SchedulerItem *item, uint32_t now) {
  // Resolve the component and (for SELF_POINTER/deferred items) the source name from the shared
  // union slot with a single name-type check. Self-keyed items have no owning component; their slot
  // holds the source name (e.g. the owning script), published so deferred work chained inside the
  // callback re-captures it and the blocking warning can name the script instead of "<null>".
  Component *component;
  const LogString *source;
  if (item->get_name_type() == NameType::SELF_POINTER) {
    component = nullptr;
    source = item->source_name;
  } else {
    component = item->component;
    source = nullptr;
  }
  // Guard publishes the item's identity + dispatch time, then times the callback.
  LoopBlockingGuard guard{component, source, now};
  item->callback.run_();
  uint32_t end = guard.finish();
  // Feed the watchdog after each scheduled item (both main heap and defer
  // queue paths go through here). A run of back-to-back callbacks cannot
  // starve the wdt. The inline fast path is a load + sub + branch — nearly
  // free when the 3 ms rate limit hasn't elapsed.
  App.feed_wdt_with_time(end);
  return end;
}

// Common implementation for cancel operations - handles locking
bool HOT Scheduler::cancel_item_(const void *owner, NameType name_type, uintptr_t key, SchedulerItem::Type type) {
  SchedulerLockGuard guard{this->lock_};
  // Public cancel path uses default find_first=false to cancel ALL matches because
  // DelayAction parallel mode (skip_cancel=true) can create multiple items with the same key.
  return this->cancel_item_locked_(owner, name_type, key, type);
}

// Helper to cancel matching items - must be called with lock held.
// When find_first=true, stops after the first match and exits across containers
// (used by set_timer_common_ where cancel-before-add guarantees at most one match).
// When find_first=false, cancels ALL matches across all containers (needed for
// public cancel path where DelayAction parallel mode can create duplicates).
size_t Scheduler::mark_matching_items_removed_slow_locked_(std::vector<SchedulerItem *> &container, const void *owner,
                                                           NameType name_type, uintptr_t key, SchedulerItem::Type type,
                                                           bool find_first) {
  size_t count = 0;
  for (auto *item : container) {
    if (this->matches_item_locked_(item, owner, name_type, key, type)) {
      this->set_item_removed_(item, true);
      if (find_first)
        return 1;
      count++;
    }
  }
  return count;
}

bool HOT Scheduler::cancel_item_locked_(const void *owner, NameType name_type, uintptr_t key, SchedulerItem::Type type,
                                        bool find_first) {
  // Early return if static string name is invalid
  if (name_type == NameType::STATIC_STRING && key == 0) {
    return false;
  }

  size_t total_cancelled = 0;

#ifndef ESPHOME_THREAD_SINGLE
  // Mark items in defer queue as cancelled (they'll be skipped when processed)
  if (type == SchedulerItem::TIMEOUT) {
    total_cancelled +=
        this->mark_matching_items_removed_locked_(this->defer_queue_, owner, name_type, key, type, find_first);
    if (find_first && total_cancelled > 0)
      return true;
  }
#endif /* not ESPHOME_THREAD_SINGLE */

  // Cancel items in the main heap
  // We only mark items for removal here - never recycle directly.
  // The main loop may be executing an item's callback right now, and recycling
  // would destroy the callback while it's running (use-after-free).
  // Only the main loop in call() should recycle items after execution completes.
  {
    size_t heap_cancelled =
        this->mark_matching_items_removed_locked_(this->items_, owner, name_type, key, type, find_first);
    total_cancelled += heap_cancelled;
    this->to_remove_add_locked_(heap_cancelled);
    if (find_first && total_cancelled > 0)
      return true;
  }

  // Cancel items in to_add_
  total_cancelled += this->mark_matching_items_removed_locked_(this->to_add_, owner, name_type, key, type, find_first);

  return total_cancelled > 0;
}

// Recycle a SchedulerItem back to the freelist for reuse.
// IMPORTANT: Caller must hold the scheduler lock.
void Scheduler::recycle_item_main_loop_(SchedulerItem *item) {
  // Free before pooling, so nothing it runs can be handed this item while a cleanup still lists it
  item->callback.release_();
#ifdef ESPHOME_DEBUG_SCHEDULER
  this->scheduler_item_pool_size_++;
  this->debug_recycled_pending_++;
  this->debug_recycled_pool_size_ = this->scheduler_item_pool_size_;
#endif
  item->next_free = this->scheduler_item_pool_head_;
  this->scheduler_item_pool_head_ = item;
}

// Shrink a SchedulerItem* vector's capacity to its current size.
// std::vector::shrink_to_fit() is non-binding and our toolchain ignores it; the classic
// swap-with-copy idiom (std::vector<T>(other).swap(other)) instantiates the iterator-range
// constructor which pulls in std::__throw_bad_array_new_length and ~120 B of related
// stdlib RTTI/typeinfo. Build into a temp via reserve + push_back instead, then move-assign:
// reserve uses operator new (throws bad_alloc, already linked) and push_back without growth
// is the noexcept tail path. Move-assign just swaps pointers.
// Out-of-line + noinline so the callers in trim_freelist() share one body.
void __attribute__((noinline)) Scheduler::shrink_scheduler_vector_(std::vector<SchedulerItem *> *v) {
  if (v->capacity() == v->size())
    return;  // already exact, common after a quiet period
  std::vector<SchedulerItem *> tmp;
  tmp.reserve(v->size());
  for (SchedulerItem *p : *v)
    tmp.push_back(p);
  *v = std::move(tmp);
}

void Scheduler::trim_freelist() {
  size_t freed = 0;
  {
    SchedulerLockGuard guard{this->lock_};
    SchedulerItem *item = this->scheduler_item_pool_head_;
    while (item != nullptr) {
      SchedulerItem *next = item->next_free;
      delete item;
#ifdef ESPHOME_DEBUG_SCHEDULER
      this->debug_live_items_--;
#endif
      item = next;
      freed++;
    }
    this->scheduler_item_pool_head_ = nullptr;
#ifdef ESPHOME_DEBUG_SCHEDULER
    this->scheduler_item_pool_size_ = 0;
#endif

    // items_/to_add_/defer_queue_ retain their boot-peak vector capacity (vector grows
    // by doubling and otherwise keeps the peak). Reclaim that slack as well.
    shrink_scheduler_vector_(&this->items_);
    shrink_scheduler_vector_(&this->to_add_);
#ifndef ESPHOME_THREAD_SINGLE
    shrink_scheduler_vector_(&this->defer_queue_);
#endif
  }

#ifdef ESPHOME_DEBUG_SCHEDULER
  ESP_LOGD(TAG, "Freelist trimmed (%zu items freed)", freed);
#else
  (void) freed;
#endif
}

#ifdef ESPHOME_DEBUG_SCHEDULER
void Scheduler::debug_log_timer_(const DebugTimerLog &log, SchedulerItem::Type type, NameType name_type, uintptr_t key,
                                 uint32_t delay, uint32_t offset) {
  if (log.pool_size > 0) {
    ESP_LOGD(TAG, "Reused item from pool (pool size now: %zu)", log.pool_size - 1);
  } else {
    ESP_LOGD(TAG, "Allocated new item (pool empty)");
  }
  if (log.source == nullptr)
    return;

  // Validate static strings in debug mode
  if (name_type == NameType::STATIC_STRING && key != 0) {
    validate_static_string(reinterpret_cast<const char *>(key), log.name);  // NOLINT(performance-no-int-to-ptr)
  }

  SchedulerNameLog name_log;
  const char *name = (name_type == NameType::STATIC_STRING && key != 0) ? log.name : name_log.format(name_type, key);
  const char *type_name = LOG_STR_ARG(SchedulerItem::type_str(type));
  if (type == SchedulerItem::TIMEOUT) {
    ESP_LOGD(TAG, "set_%s(name='%s/%s', %s=%" PRIu32 ")", type_name, LOG_STR_ARG(log.source), name, type_name, delay);
  } else {
    ESP_LOGD(TAG, "set_%s(name='%s/%s', %s=%" PRIu32 ", offset=%" PRIu32 ")", type_name, LOG_STR_ARG(log.source), name,
             type_name, delay, offset);
  }
}

void Scheduler::debug_log_recycled_() {
  for (; this->debug_recycled_pending_ > 0; this->debug_recycled_pending_--) {
    ESP_LOGD(TAG, "Recycled item to pool (pool size now: %zu)",
             this->debug_recycled_pool_size_ - this->debug_recycled_pending_ + 1);
  }
}
#endif /* ESPHOME_DEBUG_SCHEDULER */

// Pop from freelist or allocate. IMPORTANT: caller must hold the lock and must overwrite
// `item->component` before releasing it -- the popped slot still holds the freelist link.
Scheduler::SchedulerItem *Scheduler::get_item_from_pool_locked_() {
  if (this->scheduler_item_pool_head_ != nullptr) {
    SchedulerItem *item = this->scheduler_item_pool_head_;
    this->scheduler_item_pool_head_ = item->next_free;
#ifdef ESPHOME_DEBUG_SCHEDULER
    this->scheduler_item_pool_size_--;
#endif
    return item;
  }
  auto *item = new SchedulerItem();
#ifdef ESPHOME_DEBUG_SCHEDULER
  this->debug_live_items_++;
#endif
  return item;
}

#ifdef ESPHOME_DEBUG_SCHEDULER
void SchedulerCallback::report_dropped() {
  ESP_LOGE(TAG, "SchedulerCallback dropped before reaching the scheduler");
  ESPHOME_ABORT_WITH_REASON("SchedulerCallback dropped before reaching the scheduler");
}

bool Scheduler::debug_verify_no_leak_() const {
  // Invariant: every live SchedulerItem must be in exactly one container.
  // debug_live_items_ tracks allocations minus deletions.
  size_t accounted = this->items_.size() + this->to_add_.size() + this->scheduler_item_pool_size_;
#ifndef ESPHOME_THREAD_SINGLE
  accounted += this->defer_queue_.size();
#endif
  if (accounted != this->debug_live_items_) {
    ESP_LOGE(TAG,
             "SCHEDULER LEAK DETECTED: live=%" PRIu32 " but accounted=%" PRIu32 " (items=%" PRIu32 " to_add=%" PRIu32
             " pool=%" PRIu32
#ifndef ESPHOME_THREAD_SINGLE
             " defer=%" PRIu32
#endif
             ")",
             static_cast<uint32_t>(this->debug_live_items_), static_cast<uint32_t>(accounted),
             static_cast<uint32_t>(this->items_.size()), static_cast<uint32_t>(this->to_add_.size()),
             static_cast<uint32_t>(this->scheduler_item_pool_size_)
#ifndef ESPHOME_THREAD_SINGLE
                 ,
             static_cast<uint32_t>(this->defer_queue_.size())
#endif
    );
    assert(false);
    return false;
  }
  return true;
}
#endif

}  // namespace esphome
