#pragma once

#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>

#include "esphome/core/helpers.h"

namespace esphome::espnow {

/// The callback of one send; its owner frees it with clear().
/// Not Callback (helpers.h), which holds one pointer: a sensor automation's [this, x] would be allocated on every send.
class SendCallback {
 public:
  SendCallback() = default;
  SendCallback(const SendCallback &) = delete;  // a copy would free the same boxed callable again
  SendCallback &operator=(const SendCallback &) = delete;

  /// Store the callable of a fresh or cleared slot: up to 8 trivially copyable bytes here, anything else on the heap.
  template<typename F> void set(F &&callback) {
    using DecayF = std::decay_t<F>;
    if (is_empty_callable(callback))
      return;
    if constexpr (sizeof(DecayF) <= sizeof(this->storage_) && alignof(DecayF) <= alignof(void *) &&
                  std::is_trivially_copyable_v<DecayF>) {
      ::new (this->storage_) DecayF(std::forward<F>(callback));
      this->op_ = [](void *storage, int status, bool destroy) {
        if (!destroy)
          (*std::launder(static_cast<DecayF *>(storage)))(status);
      };
    } else {
      // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
      ::new (this->storage_) DecayF *(new DecayF(std::forward<F>(callback)));
      this->op_ = [](void *storage, int status, bool destroy) {
        DecayF *box = *std::launder(static_cast<DecayF **>(storage));
        if (destroy) {
          delete box;  // NOLINT(cppcoreguidelines-owning-memory)
        } else {
          (*box)(status);
        }
      };
    }
  }
  void set(std::nullptr_t) {}

  void call(int status) {
    if (this->op_ != nullptr)
      this->op_(this->storage_, status, false);
  }

  void clear() {
    if (this->op_ != nullptr)
      this->op_(this->storage_, 0, true);
    this->op_ = nullptr;
  }

 private:
  void (*op_)(void *storage, int status, bool destroy){nullptr};  // runs or frees the callable in storage_
  alignas(void *) uint8_t storage_[8];                            // the callable, or a pointer to it on the heap
};

}  // namespace esphome::espnow
