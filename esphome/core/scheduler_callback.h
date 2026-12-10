#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>

#include "esphome/core/defines.h"

namespace esphome {

/// Type-erased scheduler callable, built from a callable at the call site: inline when small and trivially
/// copyable, else heap-boxed. A function taking SchedulerCallback && must pass it to the scheduler once, on every
/// path: one that is dropped leaks its box and what it captured. A boxed capture's destructor runs with the
/// scheduler lock held (as with std::function before), so it must not call the scheduler; the exception is a
/// SCHEDULER_DONT_RUN callback, freed after the lock is released, which may reschedule its own key.
/// Not Callback::create_boxed() (helpers.h): this keeps release inline and shares one ::operator delete for all
/// trivially destructible boxes.
class SchedulerCallback {
 public:
  static constexpr size_t INLINE_WORDS = 3;

  /// A timer's key, given to a callable that takes one; a struct so no integer parameter picks it up by accident.
  /// A pointer only for self-keyed timers.
  struct Key {
    uintptr_t value;
  };

  template<typename F>
  static constexpr bool FITS_INLINE = sizeof(F) <= INLINE_WORDS * sizeof(uintptr_t) &&
                                      alignof(F) <= alignof(uintptr_t) && std::is_trivially_copyable_v<F>;

  template<typename F>
    requires std::invocable<std::decay_t<F> &> || std::invocable<std::decay_t<F> &, Key>
  SchedulerCallback(F &&f) {
    using D = std::decay_t<F>;
    if constexpr (FITS_INLINE<D>) {
      this->invoke_ = [](SchedulerCallback *self) { call(*std::launder(reinterpret_cast<D *>(self->bytes_)), self); };
      ::new (this->bytes_) D(std::forward<F>(f));
    } else {
      this->invoke_ = &SchedulerCallback::invoke_boxed;
      this->boxed_.obj = ::new D(std::forward<F>(f));
      this->boxed_.run = [](SchedulerCallback *self) { call(*static_cast<D *>(self->boxed_.obj), self); };
      if constexpr (std::is_trivially_destructible_v<D> && alignof(D) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__) {
        this->boxed_.release = static_cast<void (*)(void *)>(&::operator delete);  // one for all such types
      } else {
        this->boxed_.release = [](void *obj) { ::delete static_cast<D *>(obj); };
      }
    }
  }
  SchedulerCallback(const SchedulerCallback &) = delete;
  SchedulerCallback &operator=(const SchedulerCallback &) = delete;
#ifdef ESPHOME_DEBUG_SCHEDULER
  // Catches one dropped before reaching the scheduler, at the call site (also with NDEBUG)
  ~SchedulerCallback() {
    if (this->invoke_ != nullptr)
      report_dropped();
  }
#endif

 private:
  friend class Scheduler;

  SchedulerCallback() : invoke_(nullptr) {}  // a SchedulerItem's slot, filled by take_()

  void run_() { this->invoke_(this); }
  /// Only a callable that cannot be called without a Key reads it from the item
  template<typename D> static void call(D &f, SchedulerCallback *self) {
    if constexpr (std::invocable<D &>) {
      f();
    } else {
      f(Key{item_key(self)});
    }
  }
  /// The key of the SchedulerItem holding self; defined in scheduler.h, which a keyed callable's file must include
  static inline uintptr_t item_key(const SchedulerCallback *self);
  /// Frees a boxed callable
  void release_() {
    const bool boxed = this->invoke_ == &SchedulerCallback::invoke_boxed;
#ifdef ESPHOME_DEBUG_SCHEDULER
    this->invoke_ = nullptr;  // empty for the destructor's check
#endif
    if (boxed)
      this->boxed_.release(this->boxed_.obj);
  }
  /// Moves other's callable here; other must not be run or released afterwards (only debug builds clear it).
  /// Copied as bytes (relying on GCC/Clang union and memcpy semantics) in word-sized pieces, which -Os keeps as
  /// word loads where one 12-byte copy can become a memcpy call
  void take_(SchedulerCallback &other) {
    this->invoke_ = other.invoke_;
    auto *dst = static_cast<unsigned char *>(__builtin_assume_aligned(this->bytes_, alignof(uintptr_t)));
    const auto *src = static_cast<const unsigned char *>(__builtin_assume_aligned(other.bytes_, alignof(uintptr_t)));
    for (size_t i = 0; i < sizeof(this->bytes_); i += sizeof(uintptr_t))
      __builtin_memcpy(dst + i, src + i, sizeof(uintptr_t));
#ifdef ESPHOME_DEBUG_SCHEDULER
    other.invoke_ = nullptr;  // only the debug destructor check reads other after this
#endif
  }
#ifdef ESPHOME_DEBUG_SCHEDULER
  [[noreturn]] static void report_dropped();  // defined in scheduler.cpp
#endif
  static void invoke_boxed(SchedulerCallback *self) { self->boxed_.run(self); }

  void (*invoke_)(SchedulerCallback *self);
  union {
    alignas(uintptr_t) unsigned char bytes_[INLINE_WORDS * sizeof(uintptr_t)];  // an inline callable
    struct {
      void *obj;
      void (*run)(SchedulerCallback *self);
      void (*release)(void *obj);
    } boxed_;
  };
};

static_assert(sizeof(SchedulerCallback) == (SchedulerCallback::INLINE_WORDS + 1) * sizeof(uintptr_t));

}  // namespace esphome
