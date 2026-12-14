#include <gtest/gtest.h>

#include <string>
#include <type_traits>

#include "esphome/core/helpers.h"

namespace esphome::core::testing {

using IntSlot = InstanceCallback<void(int)>;
using StringPredicate = InstanceCallback<bool(const std::string &)>;

static_assert(sizeof(IntSlot) == 2 * sizeof(void *));
static_assert(sizeof(StringPredicate) == 2 * sizeof(void *));
static_assert(std::is_trivially_copyable_v<IntSlot>);
static_assert(std::is_trivially_default_constructible_v<IntSlot>);
static_assert(std::is_aggregate_v<IntSlot>);

struct Subscriber {
  int seen{-1};
  const std::string *seen_ref{nullptr};
  std::string accept;
};

TEST(InstanceCallback, EmptyInitialisedSlotIsNotSet) {
  const IntSlot slot{};
  EXPECT_FALSE(slot.is_set());
  EXPECT_EQ(slot.instance, nullptr);
}

TEST(InstanceCallback, CaptureLessLambdaGetsInstanceAndArgs) {
  Subscriber subscriber;
  const IntSlot slot{&subscriber, [](void *self, int x) { static_cast<Subscriber *>(self)->seen = x; }};
  ASSERT_TRUE(slot.is_set());
  slot.invoke(42);
  EXPECT_EQ(subscriber.seen, 42);
}

TEST(InstanceCallback, ReturnValueAndReferenceArgumentPassThrough) {
  Subscriber subscriber;
  subscriber.accept = "yes";
  const StringPredicate slot{&subscriber, [](void *self, const std::string &value) {
                               auto *s = static_cast<Subscriber *>(self);
                               s->seen_ref = &value;
                               return value == s->accept;
                             }};
  const std::string yes = "yes";
  EXPECT_TRUE(slot.invoke(yes));
  EXPECT_EQ(subscriber.seen_ref, &yes);
  EXPECT_FALSE(slot.invoke(std::string("no")));
}

TEST(InstanceCallback, AssigningANewSlotReplacesTheOld) {
  Subscriber first;
  Subscriber second;
  auto record = [](void *self, int x) { static_cast<Subscriber *>(self)->seen = x; };
  IntSlot slot{&first, record};
  slot = IntSlot{&second, record};
  slot.invoke(7);
  EXPECT_EQ(first.seen, -1);
  EXPECT_EQ(second.seen, 7);
}

}  // namespace esphome::core::testing
