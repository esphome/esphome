#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "esphome/core/helpers.h"

namespace esphome::core::testing {

using IntCallback = Callback<void(int)>;

// Counts destructions of the copies a callable carries, to check a boxed capture is freed exactly once.
struct DestroyCounter {
  int *destroyed;
  bool live{true};
  explicit DestroyCounter(int *count) : destroyed(count) {}
  DestroyCounter(const DestroyCounter &other) = delete;
  DestroyCounter(DestroyCounter &&other) noexcept : destroyed(other.destroyed) { other.live = false; }
  DestroyCounter &operator=(const DestroyCounter &other) = delete;
  DestroyCounter &operator=(DestroyCounter &&other) = delete;
  ~DestroyCounter() {
    if (this->live)
      (*this->destroyed)++;
  }
};

template<typename F> bool fits_inline(const F & /*callable*/) { return IntCallback::fits_inline<F>(); }

TEST(CallbackFitsInline, PointerSizedConstCallableFits) {
  int value = 0;
  EXPECT_TRUE(fits_inline([&value](int x) { value = x; }));
}

TEST(CallbackFitsInline, MutableCallableDoesNotFit) {
  int calls = 0;
  EXPECT_FALSE(fits_inline([calls](int) mutable { calls++; }));
}

TEST(CallbackFitsInline, LargeCallableDoesNotFit) {
  int a = 0;
  int b = 0;
  EXPECT_FALSE(fits_inline([&a, &b](int x) { a = b = x; }));
}

TEST(CallbackCreate, InlineCallableIsCalled) {
  int value = 0;
  auto cb = IntCallback::create([&value](int x) { value = x; });
  cb.call(42);
  EXPECT_EQ(value, 42);
}

int small_seen = 0;    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
int mutable_seen = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

TEST(CallbackCreate, SmallerThanPointerCaptureIsCalled) {
  uint8_t offset = 7;
  small_seen = -1;
  auto add = [offset](int x) { small_seen = x + offset; };
  static_assert(sizeof(add) < sizeof(void *));
  ASSERT_TRUE(fits_inline(add));
  auto cb = IntCallback::create(add);
  cb.call(35);
  EXPECT_EQ(small_seen, 42);
}

void set_small_seen(int x) { small_seen = x; }

TEST(CallbackCreate, FunctionReferenceIsCalled) {
  small_seen = -1;
  auto cb = IntCallback::create(set_small_seen);
  cb.call(9);
  EXPECT_EQ(small_seen, 9);
}

TEST(CallbackCreate, CapturelessLambdaIsCalled) {
  small_seen = -1;
  auto cb = IntCallback::create([](int x) { small_seen = x * 2; });
  cb.call(21);
  EXPECT_EQ(small_seen, 42);
}

// A pointer-sized mutable lambda used to be stored inline and run on a copy, losing its state.
TEST(CallbackCreate, MutableStateIsKeptAcrossCalls) {
  auto counter = [n = 0](int x) mutable { mutable_seen = (n += x); };
  static_assert(sizeof(counter) <= sizeof(void *) && std::is_trivially_copyable_v<decltype(counter)>);
  // create() never frees its heap path; held for the whole run like a callback registered in setup().
  static auto cb = IntCallback::create(counter);
  cb.call(1);
  cb.call(2);
  EXPECT_EQ(mutable_seen, 3);
}

TEST(CallbackCreateBoxed, MutableStateIsKeptAcrossCalls) {
  int seen = 0;
  auto cb = IntCallback::create_boxed([count = 0, &seen](int x) mutable {
    count += x;
    seen = count;
  });
  cb.call(1);
  cb.call(2);
  cb.call(3);
  EXPECT_EQ(seen, 6);
  cb.free_boxed();
}

TEST(CallbackCreateBoxed, FreeDestroysCaptureExactlyOnce) {
  int destroyed = 0;
  int calls = 0;
  {
    auto cb = IntCallback::create_boxed([counter = DestroyCounter(&destroyed), &calls](int) { calls++; });
    EXPECT_EQ(destroyed, 0);
    cb.call(0);
    cb.call(0);
    EXPECT_EQ(destroyed, 0);
    cb.free_boxed();
    EXPECT_EQ(destroyed, 1);
  }
  // The Callback itself owns nothing, so going out of scope frees nothing more
  EXPECT_EQ(destroyed, 1);
  EXPECT_EQ(calls, 2);
}

TEST(LazyCallbackManager, CallWithoutCallbacksDoesNothing) {
  LazyCallbackManager<void(int)> manager;
  EXPECT_TRUE(manager.empty());
  EXPECT_EQ(manager.size(), 0u);
  manager.call(1);
  manager(2);
  EXPECT_TRUE(manager.empty());
}

TEST(LazyCallbackManager, CallRunsEveryCallbackInOrder) {
  LazyCallbackManager<void(int)> manager;
  std::vector<int> seen;
  manager.add([&seen](int x) { seen.push_back(x); });
  manager.call(1);
  EXPECT_EQ(seen, (std::vector<int>{1}));
  manager.add([&seen](int x) { seen.push_back(x * 10); });
  EXPECT_FALSE(manager.empty());
  EXPECT_EQ(manager.size(), 2u);
  manager.call(2);
  manager(3);
  EXPECT_EQ(seen, (std::vector<int>{1, 2, 20, 3, 30}));
}

// Not trivially copyable, so LazyCallbackManager borrows it instead of copying it into call_all().
// The callbacks take a mutable reference so clang-tidy does not flag the by-value Callback parameters.
struct CopyCounter {
  static int copies;
  CopyCounter() = default;
  CopyCounter(const CopyCounter & /*other*/) { ++copies; }
  CopyCounter(CopyCounter &&) noexcept = default;
};
int CopyCounter::copies = 0;

TEST(LazyCallbackManager, NonTrivialArgumentIsCopiedOncePerListenerLikeCallbackManager) {
  CopyCounter arg;
  CallbackManager<void(CopyCounter)> plain;
  plain.add([](CopyCounter & /*c*/) {});
  CopyCounter::copies = 0;
  plain.call(arg);
  const int plain_copies = CopyCounter::copies;

  LazyCallbackManager<void(CopyCounter)> lazy;
  lazy.add([](CopyCounter & /*c*/) {});
  CopyCounter::copies = 0;
  lazy.call(arg);
  EXPECT_EQ(plain_copies, 1);
  EXPECT_EQ(CopyCounter::copies, plain_copies);
}

// A copy from a mutable source marks that source, so a listener only sees a clean value if it was
// copied from a const one. Listeners take a mutable reference for the same clang-tidy reason as above.
struct SourceMarker {
  bool marked{false};
  SourceMarker() = default;
  SourceMarker(const SourceMarker &other) = default;
  SourceMarker(SourceMarker &other) : marked(other.marked) {
    other.marked = true;  // NOLINT(bugprone-copy-constructor-mutates-argument,cert-oop58-cpp)
  }
  SourceMarker(SourceMarker &&) noexcept = default;
};

template<typename Manager> static void expect_every_listener_copies_from_const_source() {
  Manager callbacks;
  std::vector<bool> seen;
  callbacks.add([&seen](SourceMarker &m) { seen.push_back(m.marked); });
  callbacks.add([&seen](SourceMarker &m) { seen.push_back(m.marked); });
  callbacks.call(SourceMarker{});
  EXPECT_EQ(seen, (std::vector<bool>{false, false}));
}

TEST(LazyCallbackManager, EveryListenerCopiesFromConstSource) {
  expect_every_listener_copies_from_const_source<LazyCallbackManager<void(SourceMarker)>>();
}

TEST(CallbackManager, EveryListenerCopiesFromConstSource) {
  expect_every_listener_copies_from_const_source<CallbackManager<void(SourceMarker)>>();
}

// Both lists pass the caller's value by reference, so a listener that publishes again (changing the
// caller's member) is seen by every later listener, and the last value they see is the final state.
template<typename Manager> static void expect_later_listener_sees_republished_value() {
  float state = 1.0f;
  float seen = 0.0f;
  Manager callbacks;
  callbacks.add([&state](float) { state = 2.0f; });
  callbacks.add([&seen](float value) { seen = value; });
  callbacks.call(state);
  EXPECT_EQ(seen, 2.0f);

  state = 1.0f;
  seen = 0.0f;
  callbacks(state);
  EXPECT_EQ(seen, 2.0f);
}

TEST(LazyCallbackManager, LaterListenerSeesRepublishedValue) {
  expect_later_listener_sees_republished_value<LazyCallbackManager<void(float)>>();
}

TEST(CallbackManager, LaterListenerSeesRepublishedValue) {
  expect_later_listener_sees_republished_value<CallbackManager<void(float)>>();
}

TEST(LazyCallbackManager, ReferenceArgumentsPassThrough) {
  std::string state = "a";
  const std::string *seen = nullptr;
  LazyCallbackManager<void(const std::string &)> callbacks;
  callbacks.add([&seen](const std::string &value) { seen = &value; });
  callbacks.call(state);
  EXPECT_EQ(seen, &state);
}

// The argument type may still be incomplete where the manager is declared; it is only checked by call().
struct SelfEvent {
  LazyCallbackManager<void(SelfEvent)> callbacks;
};
struct LateEvent;
struct LateEventSource {
  LazyCallbackManager<void(LateEvent)> callbacks;
};
struct LateEvent {
  int value;
};

TEST(LazyCallbackManager, ArgumentTypeMayBeIncompleteAtDeclaration) {
  LateEventSource source;
  int seen = 0;
  source.callbacks.add([&seen](LateEvent e) { seen = e.value; });
  source.callbacks.call(LateEvent{7});
  EXPECT_EQ(seen, 7);
}

}  // namespace esphome::core::testing
