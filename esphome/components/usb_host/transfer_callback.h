#pragma once

// Kept free of ESP-IDF headers so the callback storage can be unit tested on the host
#include "esphome/core/helpers.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <type_traits>
#include <utility>

namespace esphome::usb_host {

// used to report a transfer status
struct TransferStatus {
  uint8_t *data;
  size_t data_len;
  void *user_data;
  uint16_t error_code;
  uint8_t endpoint;
  bool success;
};

/// Runs on the USB task when a transfer completes
using TransferCallback = Callback<void(const TransferStatus &)>;
// Remove before 2027.7.0
using transfer_cb_t ESPDEPRECATED("Pass a lambda that captures at most one pointer. Removed in 2027.7.0",
                                  "2027.1.0") = std::function<void(const TransferStatus &)>;

namespace internal {
/// Heap home of a transfer callback too large to store inline; freed when the transfer is released
struct TransferCallbackBox : TransferCallback::Box {
  void (*invoke)(TransferCallbackBox *box, const TransferStatus &status);
};
/// The fn_ of every boxed callback, which is how a slot knows it holds a box
inline void invoke_boxed_transfer_callback(void *box, const TransferStatus &status) {
  auto *b = static_cast<TransferCallbackBox *>(box);
  b->invoke(b, status);
}

// Remove before 2027.7.0
// Templated on a bool, not the callable: GCC drops the warning when the callable is a std:: type
template<bool B>
ESPDEPRECATED("A USB transfer callback that captures more than one pointer allocates on every transfer. Capture "
              "one pointer and keep the rest in members. Removed in 2027.7.0",
              "2027.1.0")
void boxed_transfer_callback() {}

template<typename T> struct IsStdFunction : std::false_type {};
template<typename S> struct IsStdFunction<std::function<S>> : std::true_type {};

template<typename F> TransferCallback make_transfer_callback(F &&callback) {
  using DecayF = std::decay_t<F>;
  if constexpr (std::is_null_pointer_v<DecayF>) {
    return {};
  } else {
    // An empty std::function or null pointer stays unset, so the caller skips it
    // A function passed by name decays to a pointer here but can never be null, so it is not checked
    if constexpr (std::is_pointer_v<std::remove_reference_t<F>> || IsStdFunction<DecayF>::value) {
      if (!callback)
        return {};
    }
    if constexpr (TransferCallback::fits_inline<F>()) {
      return TransferCallback::create(std::forward<F>(callback));
    } else {
      boxed_transfer_callback<!std::is_void_v<F>>();
      struct Boxed : TransferCallbackBox {
        std::decay_t<F> fn;
        static void destroy(TransferCallback::Box *b) {
          delete static_cast<Boxed *>(b);  // NOLINT(cppcoreguidelines-owning-memory)
        }
        static void run(TransferCallbackBox *b, const TransferStatus &status) { static_cast<Boxed *>(b)->fn(status); }
      };
      auto *box = new Boxed{{{Boxed::destroy}, Boxed::run},
                            std::forward<F>(callback)};  // NOLINT(cppcoreguidelines-owning-memory)
      return {invoke_boxed_transfer_callback, static_cast<TransferCallbackBox *>(box)};
    }
  }
}

/// Free the callable if make_transfer_callback() boxed it; safe to call again afterwards
inline void free_if_boxed(TransferCallback &callback) {
  if (callback.fn_ == invoke_boxed_transfer_callback) {
    // Through the stored type, so the conversion to the Box base is a real base-class conversion
    TransferCallback::Box *box = static_cast<TransferCallbackBox *>(callback.ctx_);
    box->free(box);
    callback.fn_ = nullptr;
  }
}
}  // namespace internal

}  // namespace esphome::usb_host
