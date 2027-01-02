#include <gtest/gtest.h>

#include <cstdint>
#include <functional>
#include <string>
#include <type_traits>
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

static std::vector<int> empty_seen;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
struct EmptyForwarder {
  void operator()(int x) const { empty_seen.push_back(x); }
};
// Empty but not const-callable, so create() puts it on the heap and its instance word must be kept
struct MutableEmptyForwarder {
  static inline const MutableEmptyForwarder *last_self = nullptr;
  void operator()(int x) {
    empty_seen.push_back(x);
    last_self = this;
  }
};
static_assert(std::is_empty_v<MutableEmptyForwarder> && !IntCallback::fits_inline<MutableEmptyForwarder>());

TEST(CallbackCreate, EmptyCallableLeavesContextNull) {
  empty_seen.clear();
  auto cb = IntCallback::create(EmptyForwarder{});
  EXPECT_EQ(cb.ctx_, nullptr);
  cb.call(4);
  EXPECT_EQ(empty_seen, (std::vector<int>{4}));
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

TEST(CallbackCreateBoxed, IsBoxedOnlyForCreateBoxed) {
  int value = 0;
  auto inline_cb = IntCallback::create([&value](int x) { value = x; });
  IntCallback unset{};
  EXPECT_FALSE(inline_cb.is_boxed());
  EXPECT_FALSE(unset.is_boxed());
  inline_cb.free_if_boxed();
  unset.free_if_boxed();
  ASSERT_NE(inline_cb.fn_, nullptr);
  inline_cb.call(3);
  EXPECT_EQ(value, 3);
  auto boxed = IntCallback::create_boxed([&value](int x) { value = x; });
  EXPECT_TRUE(boxed.is_boxed());
  boxed.free_if_boxed();
}

TEST(CallbackCreateBoxed, FreeIfBoxedFreesOnceAndUnsets) {
  int destroyed = 0;
  auto cb = IntCallback::create_boxed([counter = DestroyCounter(&destroyed)](int) {});
  cb.free_if_boxed();
  EXPECT_EQ(destroyed, 1);
  EXPECT_EQ(cb.fn_, nullptr);
  cb.free_if_boxed();
  EXPECT_EQ(destroyed, 1);
}

TEST(CallbackCreateOwned, OnePointerLambdaStaysInline) {
  int seen = 0;
  auto cb = IntCallback::create_owned([&seen](int x) { seen = x; });
  ASSERT_NE(cb.fn_, nullptr);
  EXPECT_FALSE(cb.is_boxed());
  cb.call(5);
  EXPECT_EQ(seen, 5);
}

TEST(CallbackCreateOwned, LargerLambdaIsBoxedAndFreedOnce) {
  int destroyed = 0;
  int seen = 0;
  auto cb = IntCallback::create_owned([counter = DestroyCounter(&destroyed), &seen](int x) { seen = x; });
  EXPECT_TRUE(cb.is_boxed());
  cb.call(6);
  EXPECT_EQ(seen, 6);
  EXPECT_EQ(destroyed, 0);
  cb.free_if_boxed();
  EXPECT_EQ(destroyed, 1);
}

static void owned_target(int x) { empty_seen.push_back(x); }

TEST(CallbackCreateOwned, FunctionByNameIsCalled) {
  empty_seen.clear();
  auto cb = IntCallback::create_owned(owned_target);
  EXPECT_FALSE(cb.is_boxed());
  cb.call(7);
  EXPECT_EQ(empty_seen, (std::vector<int>{7}));
}

TEST(CallbackCreateOwned, EmptyCallableIsUnset) {
  void (*null_function)(int) = nullptr;
  void (*null_noexcept_function)(int) noexcept = nullptr;
  const std::function<void(int)> empty;
  auto expect_unset = [](auto &&callable) {
    auto cb = IntCallback::create_owned(callable);
    EXPECT_EQ(cb.fn_, nullptr);
    cb.free_if_boxed();  // the analyzer cannot see that the empty check returned before boxing
  };
  expect_unset(nullptr);
  expect_unset(null_function);
  expect_unset(null_noexcept_function);
  expect_unset(empty);
  expect_unset(std::function<void(int64_t)>());
}

TEST(CallbackCreateOwned, SetFunctionPointerAndStdFunctionAreCalled) {
  static int seen;
  seen = 0;
  void (*function)(int) = [](int x) { seen += x; };
  auto from_pointer = IntCallback::create_owned(function);
  auto from_function = IntCallback::create_owned(std::function<void(int)>(function));
  from_pointer.call(1);
  from_function.call(2);
  EXPECT_EQ(seen, 3);
  from_pointer.free_if_boxed();
  from_function.free_if_boxed();
}

// A capture whose destructor frees the same Callback again, as an owner's cleanup might
struct ReentrantFree {
  IntCallback *cb;
  int *destroyed;
  bool *unset_on_destroy;
  ReentrantFree(IntCallback *c, int *d, bool *u) : cb(c), destroyed(d), unset_on_destroy(u) {}
  ReentrantFree(ReentrantFree &&other) noexcept
      : cb(other.cb), destroyed(other.destroyed), unset_on_destroy(other.unset_on_destroy) {
    other.destroyed = nullptr;
  }
  ReentrantFree(const ReentrantFree &other) = delete;
  ReentrantFree &operator=(const ReentrantFree &other) = delete;
  ReentrantFree &operator=(ReentrantFree &&other) = delete;
  ~ReentrantFree() {
    if (this->destroyed == nullptr)
      return;
    (*this->destroyed)++;
    *this->unset_on_destroy = this->cb->fn_ == nullptr;
    this->cb->free_if_boxed();
  }
  void operator()(int) const {}
};

TEST(CallbackCreateBoxed, FreeIfBoxedIsSafeToReenterFromTheDestructor) {
  int destroyed = 0;
  bool unset_on_destroy = false;
  IntCallback cb{};
  cb = IntCallback::create_boxed(ReentrantFree(&cb, &destroyed, &unset_on_destroy));
  cb.free_if_boxed();
  EXPECT_EQ(destroyed, 1);
  EXPECT_TRUE(unset_on_destroy);
  EXPECT_EQ(cb.fn_, nullptr);
}

using BoolCallback = Callback<bool(int)>;
using IntResultCallback = Callback<int(int)>;

TEST(CallbackReturn, InlineCallableReturnsBool) {
  int threshold = 5;
  auto above = [&threshold](int x) { return x > threshold; };
  static_assert(BoolCallback::fits_inline<decltype(above)>());
  auto cb = BoolCallback::create(above);
  EXPECT_TRUE(cb.call(6));
  EXPECT_FALSE(cb.call(5));
  threshold = 0;
  EXPECT_TRUE(cb.call(1));
}

TEST(CallbackReturn, InlineCallableReturnsInt) {
  int offset = 40;
  auto cb = IntResultCallback::create([&offset](int x) { return x + offset; });
  EXPECT_EQ(cb.call(2), 42);
}

TEST(CallbackReturn, HeapCallableReturnsInt) {
  int scale = 3;
  int offset = 4;
  auto affine = [scale, offset, pad = std::string("x")](int x) { return x * scale + offset; };
  static_assert(!IntResultCallback::fits_inline<decltype(affine)>());
  // create() never frees its heap path; held for the whole run like a callback registered in setup().
  static auto cb = IntResultCallback::create(affine);
  EXPECT_EQ(cb.call(2), 10);
}

TEST(CallbackReturn, MutableCallableReturnsBool) {
  // create() never frees its heap path; held for the whole run like a callback registered in setup().
  static auto cb = BoolCallback::create([on = false](int) mutable { return on = !on; });
  EXPECT_TRUE(cb.call(0));
  EXPECT_FALSE(cb.call(0));
}

TEST(CallbackReturn, BoxedCallableReturnsBoolAndInt) {
  auto is_even = BoolCallback::create_boxed([pad = std::string("even")](int x) { return x % 2 == 0; });
  EXPECT_TRUE(is_even.call(4));
  EXPECT_FALSE(is_even.call(3));
  is_even.free_boxed();

  auto sum = IntResultCallback::create_boxed([total = 0](int x) mutable { return total += x; });
  EXPECT_EQ(sum.call(1), 1);
  EXPECT_EQ(sum.call(2), 3);
  sum.free_boxed();
}

int discarded_seen = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

TEST(CallbackReturn, VoidSlotDropsTheResult) {
  int seen = 0;
  auto inline_cb = IntCallback::create([&seen](int x) {
    seen = x;
    return x * 2;
  });
  inline_cb.call(7);
  EXPECT_EQ(seen, 7);

  auto boxed_cb = IntCallback::create_boxed([&seen](int x) { return seen = x + 1; });
  boxed_cb.call(7);
  EXPECT_EQ(seen, 8);
  boxed_cb.free_boxed();

  // create() never frees its heap path; held for the whole run like a callback registered in setup().
  static auto heap_cb = IntCallback::create([pad = std::string("heap")](int x) {
    discarded_seen = x;
    return pad.size();
  });
  heap_cb.call(9);
  EXPECT_EQ(discarded_seen, 9);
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

TEST(LazyCallbackManager, GrowingKeepsEveryCallbackInOrder) {
  LazyCallbackManager<void(int)> manager;
  std::vector<int> seen;
  for (int i = 0; i < 6; i++)
    manager.add([&seen, i](int x) { seen.push_back(x * 10 + i); });
  // A capture too large to store inline lives on the heap; growing the list must keep it callable
  std::string tag = "ninechars";
  manager.add([&seen, tag](int x) { seen.push_back(x * 10 + static_cast<int>(tag.size())); });
  EXPECT_EQ(manager.size(), 7u);
  manager.call(1);
  EXPECT_EQ(seen, (std::vector<int>{10, 11, 12, 13, 14, 15, 19}));
}

// The callbacks take a mutable reference so clang-tidy does not flag the by-value Callback parameters.
struct CopyCounter {
  static int copies;
  CopyCounter() = default;
  CopyCounter(const CopyCounter & /*other*/) { ++copies; }
  CopyCounter(CopyCounter &&) noexcept = default;
};
int CopyCounter::copies = 0;

// Both lists borrow the caller's argument; only the listener's own by-value parameter copies it.
template<typename Manager> static void expect_one_copy_per_listener() {
  CopyCounter arg;
  Manager callbacks;
  callbacks.add([](CopyCounter & /*c*/) {});
  CopyCounter::copies = 0;
  callbacks.call(arg);
  EXPECT_EQ(CopyCounter::copies, 1);
}

TEST(LazyCallbackManager, NonTrivialArgumentIsCopiedOncePerListener) {
  expect_one_copy_per_listener<LazyCallbackManager<void(CopyCounter)>>();
}

TEST(CallbackManager, NonTrivialArgumentIsCopiedOncePerListener) {
  expect_one_copy_per_listener<CallbackManager<void(CopyCounter)>>();
}

TEST(StaticCallbackManager, NonTrivialArgumentIsCopiedOncePerListener) {
  expect_one_copy_per_listener<StaticCallbackManager<1, void(CopyCounter)>>();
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

TEST(StaticCallbackManager, EveryListenerCopiesFromConstSource) {
  expect_every_listener_copies_from_const_source<StaticCallbackManager<2, void(SourceMarker)>>();
}

TEST(StaticCallbackManager, PrebuiltInstanceSlotIsCalledWithItsInstance) {
  StaticCallbackManager<2, void(int)> callbacks;
  int seen = 0;
  const InstanceCallback<void(int)> slot{&seen, [](void *self, int x) { *static_cast<int *>(self) += x; }};
  callbacks.add(slot);
  callbacks.add({&seen, [](void *self, int x) { *static_cast<int *>(self) += 10 * x; }});
  callbacks.call(2);
  EXPECT_EQ(callbacks.size(), 2u);
  EXPECT_EQ(seen, 22);
}

TEST(StaticCallbackManager, InlineHeapAndEmptyCallablesRunInOrder) {
  empty_seen.clear();
  MutableEmptyForwarder::last_self = nullptr;
  // Static because the heap path is never freed, like a callback registered in setup()
  static StaticCallbackManager<4, void(int)> callbacks;
  uint64_t big = 100;
  uint64_t offset = 0;
  auto heap_lambda = [big, offset](int x) { empty_seen.push_back(static_cast<int>(big + offset) + x); };
  static_assert(!IntCallback::fits_inline<decltype(heap_lambda)>());
  callbacks.add([](int x) { empty_seen.push_back(-x); });
  callbacks.add(EmptyForwarder{});
  callbacks.add(heap_lambda);
  callbacks.add(MutableEmptyForwarder{});
  callbacks.call(1);
  EXPECT_EQ(empty_seen, (std::vector<int>{-1, 1, 101, 1}));
  EXPECT_NE(MutableEmptyForwarder::last_self, nullptr);
}

// A small trivially copyable argument is copied when the lazy list dispatches, so a listener that
// changes the caller's value does not change what later listeners see, as before.
TEST(LazyCallbackManager, SmallArgumentIsCopiedForTheDispatch) {
  float state = 1.0f;
  float seen = 0.0f;
  LazyCallbackManager<void(float)> callbacks;
  callbacks.add([&state](float) { state = 2.0f; });
  callbacks.add([&seen](float value) { seen = value; });
  callbacks.call(state);
  EXPECT_EQ(seen, 1.0f);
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

// Only declared: a callback may take a reference to a type the list never sees completed.
struct OpaqueEvent;
static const OpaqueEvent *opaque_seen = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

template<typename Manager> static void expect_reference_to_incomplete_type_passes_through() {
  Manager callbacks;
  callbacks.add([](const OpaqueEvent &e) { opaque_seen = &e; });
  int storage = 0;
  const auto &event = *reinterpret_cast<const OpaqueEvent *>(&storage);
  opaque_seen = nullptr;
  callbacks.call(event);
  EXPECT_EQ(opaque_seen, &event);
}

TEST(LazyCallbackManager, ReferenceToIncompleteTypePassesThrough) {
  expect_reference_to_incomplete_type_passes_through<LazyCallbackManager<void(const OpaqueEvent &)>>();
}

TEST(StaticCallbackManager, ReferenceToIncompleteTypePassesThrough) {
  expect_reference_to_incomplete_type_passes_through<StaticCallbackManager<1, void(const OpaqueEvent &)>>();
}

class BoundTarget {
 public:
  int total{0};
  const int *last_ref{nullptr};
  void register_with(StaticCallbackManager<1, void(int)> &list) { list.add(bind_method<&BoundTarget::on_add_>(this)); }
  void register_ref_with(LazyCallbackManager<void(const int &)> &list) {
    list.add(bind_method<&BoundTarget::on_ref_>(this));
  }
  bool is_positive(int x) const { return x > 0; }
  void on_ref_public(const int &x) { this->on_ref_(x); }
  void bump(int &x) { this->total += ++x; }

 protected:
  void on_add_(int x) { this->total += x; }
  void on_ref_(const int &x) { this->last_ref = &x; }
};
static_assert(IntCallback::fits_inline<BoundMethod<&BoundTarget::is_positive, BoundTarget>>());

TEST(BindMethod, ProtectedMethodRegisteredFromInsideTheClass) {
  BoundTarget target;
  StaticCallbackManager<1, void(int)> list;
  target.register_with(list);
  list.call(3);
  list.call(4);
  EXPECT_EQ(target.total, 7);
}

TEST(BindMethod, ReferenceArgumentReachesTheMethodUncopied) {
  BoundTarget target;
  LazyCallbackManager<void(const int &)> list;
  target.register_ref_with(list);
  const int value = 5;
  list.call(value);
  EXPECT_EQ(target.last_ref, &value);
}

TEST(BindMethod, FillsASingleSubscriberSlot) {
  BoundTarget target;
  const InstanceCallback<bool(int)> slot = bind_method<&BoundTarget::is_positive>(&target);
  EXPECT_EQ(slot.instance, &target);
  EXPECT_TRUE(slot.invoke(1));
  EXPECT_FALSE(slot.invoke(0));
}

TEST(BindMethod, SlotForwardsReferencesAndDropsAResultForVoid) {
  BoundTarget target;
  const InstanceCallback<void(const int &)> ref_slot = bind_method<&BoundTarget::on_ref_public>(&target);
  const int value = 5;
  ref_slot.invoke(value);
  EXPECT_EQ(target.last_ref, &value);
  const InstanceCallback<void(int)> void_slot = bind_method<&BoundTarget::is_positive>(&target);
  void_slot.invoke(1);
}

// Only a slot the method can be called through is offered, so overloads on the slot type stay unambiguous
static_assert(std::is_convertible_v<BoundMethod<&BoundTarget::is_positive, BoundTarget>, InstanceCallback<bool(int)>>);
static_assert(!std::is_convertible_v<BoundMethod<&BoundTarget::is_positive, BoundTarget>, InstanceCallback<void()>>);

TEST(BindMethod, ConstObjectFillsASlot) {
  const BoundTarget target;
  const InstanceCallback<bool(int)> slot = bind_method<&BoundTarget::is_positive>(&target);
  EXPECT_TRUE(slot.invoke(3));
}

TEST(BindMethod, LvalueReferenceHandlerTakesTheListArgument) {
  BoundTarget target;
  StaticCallbackManager<1, void(int)> list;
  list.add(bind_method<&BoundTarget::bump>(&target));
  list.call(4);
  EXPECT_EQ(target.total, 5);
}

TEST(BindMethod, ReturnValueIsPassedBack) {
  BoundTarget target;
  auto cb = Callback<bool(int)>::create(bind_method<&BoundTarget::is_positive>(&target));
  EXPECT_TRUE(cb.call(2));
  EXPECT_FALSE(cb.call(-2));
}

struct Ready {
  bool ready;
  bool is_ready() const { return this->ready; }
};

TEST(CallbackReturn, MemberFunctionPointer) {
  // Two words on most ABIs, so create() puts it on the heap; held for the whole run.
  static auto cb = Callback<bool(const Ready *)>::create(&Ready::is_ready);
  Ready yes{true};
  Ready no{false};
  EXPECT_TRUE(cb.call(&yes));
  EXPECT_FALSE(cb.call(&no));
}

}  // namespace esphome::core::testing
