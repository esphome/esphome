#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <functional>

#include "esphome/components/espnow/send_callback.h"

namespace esphome::espnow::testing {

struct Counts {
  int calls;
  int last_status;
  int heap_news;
  int heap_deletes;
  int alive;
};

static Counts &counts() {
  static Counts counts{};
  return counts;
}

// Counts its own heap allocations, so a test can tell an inline callable from a boxed one
struct HeapCounter {
  static void *operator new(size_t size) {
    counts().heap_news++;
    return std::malloc(size);  // NOLINT(cppcoreguidelines-no-malloc)
  }
  static void operator delete(void *ptr) {
    counts().heap_deletes++;
    std::free(ptr);  // NOLINT(cppcoreguidelines-no-malloc)
  }
};

template<size_t WORDS> struct Trivial : HeapCounter {
  uint32_t values[WORDS];
  void operator()(int status) const {
    counts().calls++;
    counts().last_status = status + static_cast<int>(this->values[WORDS - 1]);
  }
};

// Not trivially copyable, so it is boxed whatever its size
struct Owning : HeapCounter {
  Owning() { counts().alive++; }
  Owning(const Owning &) { counts().alive++; }
  ~Owning() { counts().alive--; }
  void operator()(int status) const {
    counts().calls++;
    counts().last_status = status;
  }
};

static void count_call(int status) {
  counts().calls++;
  counts().last_status = status;
}

class SendCallbackTest : public ::testing::Test {
 protected:
  void SetUp() override { counts() = {}; }
  SendCallback callback_;
};

TEST_F(SendCallbackTest, EmptySlotDoesNothing) {
  this->callback_.call(1);
  this->callback_.clear();
  EXPECT_EQ(counts().calls, 0);
}

TEST_F(SendCallbackTest, EightTrivialBytesStayInline) {
  this->callback_.set(Trivial<2>{{}, {5, 7}});
  this->callback_.call(100);
  this->callback_.clear();
  EXPECT_EQ(counts().calls, 1);
  EXPECT_EQ(counts().last_status, 107);
  EXPECT_EQ(counts().heap_news, 0);
  EXPECT_EQ(counts().heap_deletes, 0);
}

// GCC can judge a capturing lambda differently from a struct, so this one tells where it is stored
TEST_F(SendCallbackTest, CapturingLambdaStaysInline) {
  const void *where = nullptr;
  auto lambda = [target = &where](int) { *target = &target; };
  this->callback_.set(lambda);
  this->callback_.call(0);
  EXPECT_GE(where, static_cast<const void *>(&this->callback_));
  EXPECT_LT(where, static_cast<const void *>(&this->callback_ + 1));
  this->callback_.clear();
}

TEST_F(SendCallbackTest, LargerCallableIsBoxedAndFreedOnce) {
  this->callback_.set(Trivial<3>{{}, {5, 7, 9}});
  EXPECT_EQ(counts().heap_news, 1);
  this->callback_.call(100);
  EXPECT_EQ(counts().last_status, 109);
  EXPECT_EQ(counts().heap_deletes, 0);
  this->callback_.clear();
  this->callback_.clear();
  EXPECT_EQ(counts().heap_deletes, 1);
}

TEST_F(SendCallbackTest, NonTrivialCallableIsDestroyedOnce) {
  {
    const Owning owning;
    this->callback_.set(owning);
  }
  EXPECT_EQ(counts().alive, 1);
  this->callback_.call(3);
  EXPECT_EQ(counts().last_status, 3);
  this->callback_.clear();
  this->callback_.clear();
  EXPECT_EQ(counts().alive, 0);
  EXPECT_EQ(counts().heap_news, 1);
  EXPECT_EQ(counts().heap_deletes, 1);
}

TEST_F(SendCallbackTest, ClearedSlotRunsNothingAndTakesAnother) {
  this->callback_.set(Trivial<1>{{}, {1}});
  this->callback_.clear();
  this->callback_.call(1);
  EXPECT_EQ(counts().calls, 0);

  this->callback_.set(Owning{});
  this->callback_.call(4);
  this->callback_.clear();
  this->callback_.set(Trivial<1>{{}, {1}});
  this->callback_.call(5);
  this->callback_.clear();
  EXPECT_EQ(counts().calls, 2);
  EXPECT_EQ(counts().last_status, 6);
  EXPECT_EQ(counts().alive, 0);
}

TEST_F(SendCallbackTest, MutableLambdaKeepsItsState) {
  this->callback_.set([count = 0](int) mutable { counts().last_status = ++count; });
  this->callback_.call(0);
  this->callback_.call(0);
  EXPECT_EQ(counts().last_status, 2);
  this->callback_.clear();
}

TEST_F(SendCallbackTest, NullCallbacksLeaveTheSlotEmpty) {
  void (*null_function)(int) = nullptr;
  const std::function<void(int)> empty;
  this->callback_.set(nullptr);
  this->callback_.call(1);
  this->callback_.set(null_function);
  this->callback_.call(1);
  this->callback_.set(empty);
  this->callback_.call(1);
  this->callback_.set(std::function<void(int)>());
  this->callback_.call(1);
  this->callback_.clear();
  EXPECT_EQ(counts().calls, 0);
}

TEST_F(SendCallbackTest, FunctionsAndStdFunctionsAreCalled) {
  this->callback_.set(count_call);
  this->callback_.call(1);
  this->callback_.clear();
  this->callback_.set(&count_call);
  this->callback_.call(2);
  this->callback_.clear();
  this->callback_.set(std::function<void(int)>(count_call));
  this->callback_.call(3);
  this->callback_.clear();
  EXPECT_EQ(counts().calls, 3);
  EXPECT_EQ(counts().last_status, 3);
}

}  // namespace esphome::espnow::testing
