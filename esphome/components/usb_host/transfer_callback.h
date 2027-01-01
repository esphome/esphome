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
  if constexpr (std::is_null_pointer_v<std::decay_t<F>>) {
    return {};
  } else {
    // A null function pointer or an empty std::function stays unset, so the caller skips it
    // Not std::is_assignable: after it, GCC says a capturing lambda is not trivially copyable, which boxes it
    if constexpr (std::is_pointer_v<std::remove_reference_t<F>> || IsStdFunction<std::decay_t<F>>::value) {
      if (!callback)
        return {};
    }
    if constexpr (TransferCallback::fits_inline<F>()) {
      return TransferCallback::create(std::forward<F>(callback));
    } else {
      boxed_transfer_callback<!std::is_void_v<F>>();
      return TransferCallback::create_boxed(std::forward<F>(callback));
    }
  }
}
}  // namespace internal

}  // namespace esphome::usb_host
