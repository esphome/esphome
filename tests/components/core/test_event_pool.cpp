#include "esphome/core/event_pool.h"
#include "esphome/core/lock_free_queue.h"

#include <gtest/gtest.h>

#include <iterator>
#include <set>
#include <type_traits>

namespace esphome::core::testing {

struct PoolItem {
  int value{0};
  // EventPool contract: release() cleans up per-object state; nothing here.
  void release() {}
};

// Every pool test runs with the slots inside the pool and in a heap buffer
template<typename HeapSlots> class EventPool : public ::testing::Test {
 protected:
  template<uint8_t SIZE> using Pool = esphome::EventPool<PoolItem, SIZE, HeapSlots::value>;
};
using SlotLayouts = ::testing::Types<std::false_type, std::true_type>;
TYPED_TEST_SUITE(EventPool, SlotLayouts);

TYPED_TEST(EventPool, AllocateUpToCapacityThenNull) {
  typename TestFixture::template Pool<4> pool;
  PoolItem *items[4];
  for (auto *&item : items) {
    item = pool.allocate();
    ASSERT_NE(item, nullptr);
  }
  // At capacity: the pool refuses rather than growing past SIZE.
  EXPECT_EQ(pool.allocate(), nullptr);
}

TYPED_TEST(EventPool, FullDrainRetainsEveryObject) {
  // Pins the SIZE + 1 free-list sizing: a fully returned pool must hold all
  // SIZE objects. With a SIZE-slot ring (capacity SIZE - 1) the last release()
  // of a full drain was dropped, permanently orphaning one object.
  typename TestFixture::template Pool<4> pool;
  PoolItem *items[4];
  for (auto *&item : items)
    item = pool.allocate();
  for (auto *item : items)
    pool.release(item);

  // Every object must be allocatable again — no orphan, no new creation
  // (total_created_ is already at SIZE, so a lost object would surface as a
  // nullptr on the fourth allocation).
  std::set<PoolItem *> seen;
  for (int i = 0; i < 4; i++) {
    PoolItem *item = pool.allocate();
    ASSERT_NE(item, nullptr);
    seen.insert(item);
  }
  // And they are the same four objects, recycled rather than re-created.
  for (auto *item : items)
    EXPECT_TRUE(seen.count(item) == 1);
  EXPECT_EQ(pool.allocate(), nullptr);
}

TYPED_TEST(EventPool, RepeatedDrainCyclesAreStable) {
  typename TestFixture::template Pool<3> pool;
  // Several full allocate/release cycles: capacity must not shrink over time.
  for (int cycle = 0; cycle < 10; cycle++) {
    PoolItem *items[3];
    for (auto *&item : items) {
      item = pool.allocate();
      ASSERT_NE(item, nullptr);
    }
    EXPECT_EQ(pool.allocate(), nullptr);
    for (auto *item : items)
      pool.release(item);
  }
}

TYPED_TEST(EventPool, ReleaseNullptrIsSafe) {
  typename TestFixture::template Pool<2> pool;
  pool.release(nullptr);
  EXPECT_NE(pool.allocate(), nullptr);
}

TYPED_TEST(EventPool, WarmFullyPopulatesThePool) {
  // warm()'s guarantee is invisible at runtime: no later allocate() may touch
  // malloc(). Fully populated means SIZE allocations succeed from the free
  // list and the SIZE + 1-th refuses.
  typename TestFixture::template Pool<4> pool;
  ASSERT_TRUE(pool.warm());
  PoolItem *items[4];
  for (auto *&item : items) {
    item = pool.allocate();
    ASSERT_NE(item, nullptr);
  }
  EXPECT_EQ(pool.allocate(), nullptr);
}

TYPED_TEST(EventPool, WarmIsIdempotent) {
  typename TestFixture::template Pool<3> pool;
  ASSERT_TRUE(pool.warm());
  ASSERT_TRUE(pool.warm());
  // Still exactly SIZE objects: no growth past capacity.
  PoolItem *items[3];
  for (auto *&item : items) {
    item = pool.allocate();
    ASSERT_NE(item, nullptr);
  }
  EXPECT_EQ(pool.allocate(), nullptr);
}

TYPED_TEST(EventPool, AllocateAfterWarmRecyclesTheWarmedObjects) {
  // The objects handed out after warm() are the ones warm() created,
  // recycled rather than re-created.
  typename TestFixture::template Pool<4> pool;
  ASSERT_TRUE(pool.warm());
  std::set<PoolItem *> first_round;
  PoolItem *items[4];
  for (auto *&item : items) {
    item = pool.allocate();
    first_round.insert(item);
  }
  for (auto *item : items)
    pool.release(item);
  for (int i = 0; i < 4; i++) {
    PoolItem *item = pool.allocate();
    ASSERT_NE(item, nullptr);
    EXPECT_TRUE(first_round.count(item) == 1);
  }
}

TYPED_TEST(EventPool, WarmTopsUpWithEntriesOutstanding) {
  // warm() counts existing entries (free or checked out) instead of failing
  // when some are outstanding: it tops the pool up from any state.
  typename TestFixture::template Pool<4> pool;
  PoolItem *held = pool.allocate();
  ASSERT_NE(held, nullptr);
  ASSERT_TRUE(pool.warm());
  // The held object plus three more accounts for all SIZE entries.
  PoolItem *items[3];
  for (auto *&item : items) {
    item = pool.allocate();
    ASSERT_NE(item, nullptr);
  }
  EXPECT_EQ(pool.allocate(), nullptr);
}

TEST(EventPoolHeapSlots, SlotsLiveOutsideThePool) {
  esphome::EventPool<PoolItem, 4, true> pool;
  const auto *slots = static_cast<const char *>(pool.slot_storage());
  ASSERT_NE(slots, nullptr);
  const auto *self = reinterpret_cast<const char *>(&pool);
  EXPECT_TRUE(slots < self || slots >= self + sizeof(pool));
}

TEST(LockFreeQueueWordSlots, FifoAcrossWrapAround) {
  esphome::LockFreeQueue<PoolItem, 4, true> q;
  ASSERT_NE(q.slot_storage(), nullptr);
  PoolItem v[6];
  for (int round = 0; round < 2; round++) {
    EXPECT_TRUE(q.push(&v[round * 3]));
    EXPECT_TRUE(q.push(&v[round * 3 + 1]));
    EXPECT_TRUE(q.push(&v[round * 3 + 2]));
    EXPECT_TRUE(q.full());
    EXPECT_FALSE(q.push(&v[0]));
    EXPECT_EQ(q.pop(), &v[round * 3]);
    EXPECT_EQ(q.pop(), &v[round * 3 + 1]);
    EXPECT_EQ(q.pop(), &v[round * 3 + 2]);
    EXPECT_EQ(q.pop(), nullptr);
  }
  EXPECT_EQ(q.get_and_reset_dropped_count(), 2u);
}

}  // namespace esphome::core::testing
