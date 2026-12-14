#include <gtest/gtest.h>
#include <functional>

// The tests use the deprecated boxed path on purpose; its warning is reported in the header
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#include "esphome/components/usb_host/transfer_callback.h"
#pragma GCC diagnostic pop

namespace esphome::usb_host::testing {

using internal::free_if_boxed;
using internal::invoke_boxed_transfer_callback;
using internal::make_transfer_callback;

static bool is_boxed(const TransferCallback &cb) { return cb.fn_ == invoke_boxed_transfer_callback; }

// Counts live copies, so a leaked or doubly freed box shows up as a wrong count
struct Counted {
  static inline int live = 0;
  int *calls;
  int padding{0};  // two words, too large to store inline
  explicit Counted(int *calls) : calls(calls) { ++live; }
  Counted(const Counted &other) : calls(other.calls), padding(other.padding) { ++live; }
  ~Counted() { --live; }
  void operator()(const TransferStatus &status) const { *this->calls += status.data_len; }
};

TEST(UsbHostTransferCallback, OnePointerCaptureIsStoredInline) {
  int calls = 0;
  int *target = &calls;
  auto cb = make_transfer_callback([target](const TransferStatus &status) { *target += status.data_len; });
  EXPECT_FALSE(is_boxed(cb));
  cb.call(TransferStatus{.data_len = 3});
  EXPECT_EQ(calls, 3);
  free_if_boxed(cb);
  EXPECT_NE(cb.fn_, nullptr);
}

TEST(UsbHostTransferCallback, LargerCallableIsBoxedAndFreedOnce) {
  Counted::live = 0;
  int calls = 0;
  {
    auto cb = make_transfer_callback(Counted(&calls));
    EXPECT_TRUE(is_boxed(cb));
    EXPECT_EQ(Counted::live, 1);
    // A transfer slot holds a copy of the Callback; only that copy is freed
    TransferCallback slot = cb;
    slot.call(TransferStatus{.data_len = 2});
    EXPECT_EQ(calls, 2);
    free_if_boxed(slot);
    EXPECT_EQ(Counted::live, 0);
    EXPECT_EQ(slot.fn_, nullptr);
    // Releasing the slot again must not free the box twice
    free_if_boxed(slot);
    EXPECT_EQ(Counted::live, 0);
  }
  EXPECT_EQ(Counted::live, 0);
}

TEST(UsbHostTransferCallback, StdFunctionIsBoxed) {
  int calls = 0;
  std::function<void(const TransferStatus &)> fn = [&calls](const TransferStatus &status) { calls += status.data_len; };
  auto cb = make_transfer_callback(fn);
  EXPECT_TRUE(is_boxed(cb));
  cb.call(TransferStatus{.data_len = 5});
  EXPECT_EQ(calls, 5);
  free_if_boxed(cb);
  EXPECT_EQ(cb.fn_, nullptr);
}

// An empty callback stays unset, so callers skip it
TEST(UsbHostTransferCallback, EmptyCallbacksStayUnset) {
  std::function<void(const TransferStatus &)> empty;
  auto from_function = make_transfer_callback(empty);
  EXPECT_EQ(from_function.fn_, nullptr);
  free_if_boxed(from_function);  // the analyzer cannot see that the empty check returned before boxing
  EXPECT_EQ(make_transfer_callback(nullptr).fn_, nullptr);
  // Mirrors transfer_in()/transfer_out()/control_transfer(): F defaults to nullptr_t, so `{}` deduces
  auto wrap = []<typename F = std::nullptr_t>(F &&cb) { return make_transfer_callback(std::forward<F>(cb)); };
  EXPECT_EQ(wrap({}).fn_, nullptr);
  void (*null_fn)(const TransferStatus &) = nullptr;
  auto from_pointer = make_transfer_callback(null_fn);
  EXPECT_EQ(from_pointer.fn_, nullptr);
  // An empty std::function of any signature that accepts a TransferStatus stays unset too
  std::function<void(TransferStatus)> other_signature;
  auto from_other = make_transfer_callback(other_signature);
  EXPECT_EQ(from_other.fn_, nullptr);
  free_if_boxed(from_other);
}

static int named_calls = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static void named_callback(const TransferStatus &status) { named_calls += static_cast<int>(status.data_len); }

TEST(UsbHostTransferCallback, FunctionByNameIsStoredInline) {
  auto cb = make_transfer_callback(named_callback);
  EXPECT_FALSE(is_boxed(cb));
  cb.call(TransferStatus{.data_len = 3});
  EXPECT_EQ(named_calls, 3);
}

}  // namespace esphome::usb_host::testing
