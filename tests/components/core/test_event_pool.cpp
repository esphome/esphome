#include "esphome/core/event_pool.h"
#include "esphome/core/lock_free_queue.h"
#include "esphome/core/word_access.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <set>
#include <thread>
#include <type_traits>

namespace esphome {

namespace core::testing {
struct FlagsItem {
  uint32_t value;
  void release() {}
};
static int last_ram_flags;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
}  // namespace core::testing

// Records the flags a pool of FlagsItem asks for
template<> class RAMAllocator<core::testing::FlagsItem> {
 public:
  static constexpr uint8_t NONE = 0;
  static constexpr uint8_t ALLOC_INTERNAL = 1 << 1;
  RAMAllocator(uint8_t flags) { core::testing::last_ram_flags = flags; }
  core::testing::FlagsItem *allocate(size_t n) {
    // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
    return static_cast<core::testing::FlagsItem *>(malloc(n * sizeof(core::testing::FlagsItem)));
  }
  void deallocate(core::testing::FlagsItem *p, size_t n) { free(p); }  // NOLINT(cppcoreguidelines-no-malloc)
};

}  // namespace esphome

namespace esphome::core::testing {

// Trivial and whole words, so every storage mode can hold it
struct PoolItem {
  uint32_t value;
  // EventPool contract: release() cleans up per-object state; nothing here.
  void release() {}
};

using esphome::EventPoolStorage;

// Every pool test runs with the slots inside the pool, in a heap buffer, and with the objects word-only too
template<typename Storage> class EventPool : public ::testing::Test {
 protected:
  template<uint8_t SIZE> using Pool = esphome::EventPool<PoolItem, SIZE, Storage::value>;
};
using SlotLayouts =
    ::testing::Types<std::integral_constant<EventPoolStorage, EventPoolStorage::EVENT_POOL_STORAGE_INLINE>,
                     std::integral_constant<EventPoolStorage, EventPoolStorage::EVENT_POOL_STORAGE_WORD_ONLY_SLOTS>,
                     std::integral_constant<EventPoolStorage, EventPoolStorage::EVENT_POOL_STORAGE_WORD_ONLY>>;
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

TYPED_TEST(EventPool, KeepsNoMoreThanItsFreeList) {
  using Pool = typename TestFixture::template Pool<4>;
  constexpr bool heap_slots = TypeParam::value != EventPoolStorage::EVENT_POOL_STORAGE_INLINE;
  EXPECT_EQ(sizeof(Pool), sizeof(LockFreeQueue<PoolItem, 5, heap_slots>));
}

TYPED_TEST(EventPool, ReusesEveryObjectAcrossThreads) {
  static constexpr int CYCLES = 20000;  // Wraps the free list thousands of times
  typename TestFixture::template Pool<4> pool;
  LockFreeQueue<PoolItem, 5> handed_over;
  // Ends the loops if an object is lost
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  const auto running = [&]() { return std::chrono::steady_clock::now() < deadline; };

  int released = 0;
  std::thread consumer([&]() {
    while (released < CYCLES && running()) {
      PoolItem *item = handed_over.pop();
      pool.release(item);
      released += item != nullptr;
      if (item == nullptr)
        std::this_thread::yield();
    }
  });
  std::set<PoolItem *> seen;
  int allocated = 0;
  while (allocated < CYCLES && running()) {
    PoolItem *item = pool.allocate();
    allocated += handed_over.push(item);
    seen.insert(item);
    if (item == nullptr)
      std::this_thread::yield();
  }
  consumer.join();
  EXPECT_EQ(released, CYCLES);

  seen.erase(nullptr);
  std::set<PoolItem *> reused;
  for (int i = 0; i < 4; i++)
    reused.insert(pool.allocate());
  EXPECT_EQ(reused.count(nullptr), 0u);
  EXPECT_EQ(reused.size(), 4u);
  EXPECT_EQ(pool.allocate(), nullptr);
  seen.insert(reused.begin(), reused.end());
  EXPECT_EQ(seen.size(), 4u);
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
  // (the created count is already at SIZE, so a lost object would surface as a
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
  using Inline = esphome::EventPool<PoolItem, 16, EventPoolStorage::EVENT_POOL_STORAGE_INLINE>;
  using WordOnlySlots = esphome::EventPool<PoolItem, 16, EventPoolStorage::EVENT_POOL_STORAGE_WORD_ONLY_SLOTS>;
  WordOnlySlots pool;
  EXPECT_TRUE(pool.slots_allocated());
  // The 17 slot pointers are not part of the pool object
  EXPECT_LT(sizeof(WordOnlySlots) + 16 * sizeof(void *), sizeof(Inline) + sizeof(void *));
}

// A pool member of a type that is only declared yet, as event headers do
struct ForwardDeclared;
struct HoldsAPool {
  esphome::EventPool<ForwardDeclared, 2> pool;
};
struct ForwardDeclared {
  void release() {}
};

TEST(EventPool, MemberOfAForwardDeclaredType) {
  HoldsAPool holder;
  EXPECT_NE(holder.pool.allocate(), nullptr);
}

// Trivial, whole words: what a word-only pool holds
struct WordItem {
  uint32_t words[3];
};

// Pointer alignment is 8 bytes on a 64-bit host; word-only pools there take it (malloc() gives it)
struct PointerItem {
  void *data;
  uint32_t length;
};

TEST(EventPoolWordOnly, HostTakesPointerAlignment) {
  esphome::EventPool<PointerItem, 1, EventPoolStorage::EVENT_POOL_STORAGE_WORD_ONLY> pool;
  PointerItem *item = pool.allocate();
  ASSERT_NE(item, nullptr);
  EXPECT_EQ(reinterpret_cast<uintptr_t>(item) % alignof(PointerItem), 0u);
  pool.release(item);
}

TEST(EventPoolWordOnly, ObjectsAreZeroedAndNeverTouched) {
  esphome::EventPool<WordItem, 2, EventPoolStorage::EVENT_POOL_STORAGE_WORD_ONLY> pool;
  ASSERT_TRUE(pool.slots_allocated());
  WordItem *item = pool.allocate();
  ASSERT_NE(item, nullptr);
  WordItem read{};
  word_copy(&read, item, 3);
  EXPECT_EQ(read.words[0] | read.words[1] | read.words[2], 0u);
  // release() and a later allocate() leave what the caller stored alone
  const WordItem stored{{0xA5A5A5A5, 0, 7}};
  word_copy(item, &stored, 3);
  pool.release(item);
  EXPECT_EQ(pool.allocate(), item);
  word_copy(&read, item, 3);
  EXPECT_EQ(memcmp(&read, &stored, sizeof(stored)), 0);
  pool.release(item);
}

// Counts what the pool does to each object, for the modes that construct, release and destroy them
struct LifecycleCounts {
  int constructed;
  int released;
  int destroyed;
};
LifecycleCounts &lifecycle_counts() {
  static LifecycleCounts counts{};
  return counts;
}

struct CountedItem {
  CountedItem() { lifecycle_counts().constructed++; }
  ~CountedItem() { lifecycle_counts().destroyed++; }
  void release() { lifecycle_counts().released++; }
  uint32_t value{0};
};

template<typename Storage> class EventPoolLifecycle : public ::testing::Test {
 protected:
  void SetUp() override { lifecycle_counts() = {}; }
  using Pool = esphome::EventPool<CountedItem, 2, Storage::value>;
};
using ConstructedLayouts =
    ::testing::Types<std::integral_constant<EventPoolStorage, EventPoolStorage::EVENT_POOL_STORAGE_INLINE>,
                     std::integral_constant<EventPoolStorage, EventPoolStorage::EVENT_POOL_STORAGE_WORD_ONLY_SLOTS>>;
TYPED_TEST_SUITE(EventPoolLifecycle, ConstructedLayouts);

TYPED_TEST(EventPoolLifecycle, ConstructsOnceReleasesEachReturnDestroysAtTheEnd) {
  {
    typename TestFixture::Pool pool;
    CountedItem *first = pool.allocate();
    CountedItem *second = pool.allocate();
    EXPECT_EQ(lifecycle_counts().constructed, 2);
    pool.release(first);
    EXPECT_EQ(lifecycle_counts().released, 1);
    // Reused, not constructed again
    EXPECT_EQ(pool.allocate(), first);
    EXPECT_EQ(lifecycle_counts().constructed, 2);
    pool.release(first);
    pool.release(second);
    EXPECT_EQ(lifecycle_counts().released, 3);
    EXPECT_EQ(lifecycle_counts().destroyed, 0);
  }
  EXPECT_EQ(lifecycle_counts().destroyed, 2);
}

// Flags the pool's allocation passed to RAMAllocator, or -1 if it did not use one
template<EventPoolStorage STORAGE, uint8_t... FLAGS> int flags_used() {
  esphome::EventPool<FlagsItem, 2, STORAGE, FLAGS...> pool;
  last_ram_flags = -1;
  EXPECT_TRUE(pool.warm());
  return last_ram_flags;
}

TEST(EventPoolRamFlags, ReachTheAllocator) {
  constexpr uint8_t internal = RAMAllocator<FlagsItem>::ALLOC_INTERNAL;
  constexpr uint8_t none = RAMAllocator<FlagsItem>::NONE;
  constexpr auto inline_slots = EventPoolStorage::EVENT_POOL_STORAGE_INLINE;
  constexpr auto word_only_slots = EventPoolStorage::EVENT_POOL_STORAGE_WORD_ONLY_SLOTS;
  EXPECT_EQ(flags_used<inline_slots>(), internal);
  EXPECT_EQ((flags_used<inline_slots, none>()), none);
  EXPECT_EQ(flags_used<word_only_slots>(), internal);
  EXPECT_EQ((flags_used<word_only_slots, none>()), none);
}

TEST(EventPoolRamFlags, WordOnlyObjectsBypassTheAllocator) {
  EXPECT_EQ((flags_used<EventPoolStorage::EVENT_POOL_STORAGE_WORD_ONLY, RAMAllocator<FlagsItem>::NONE>()), -1);
}

TEST(LockFreeQueueWordSlots, FifoAcrossWrapAround) {
  esphome::LockFreeQueue<PoolItem, 4, true> q;
  ASSERT_TRUE(q.slots_allocated());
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
