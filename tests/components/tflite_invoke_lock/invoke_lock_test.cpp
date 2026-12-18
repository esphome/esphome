#include <gtest/gtest.h>

#include <atomic>
#include <thread>

#include "esphome/components/tflite_invoke_lock/invoke_lock.h"

namespace esphome::tflite_invoke_lock::testing {

TEST(InvokeLockTest, ANestedLockOnTheSameTaskIsRefused) {
  EXPECT_FALSE(InvokeLock::held_by_current_task());
  {
    InvokeLock outer;
    EXPECT_TRUE(outer.acquired());
    {
      InvokeLock nested;
      EXPECT_FALSE(nested.acquired());
    }
    // Leaving the refused lock does not release the outer one.
    EXPECT_TRUE(InvokeLock::held_by_current_task());
  }
  EXPECT_FALSE(InvokeLock::held_by_current_task());
  InvokeLock again;
  EXPECT_TRUE(again.acquired());
}

namespace {
/// Whether another thread can take the mutex right now; it gives it back at once.
bool another_thread_can_lock() {
  bool locked = false;
  std::thread probe([&locked]() {
    EXPECT_FALSE(InvokeLock::held_by_current_task());
    locked = internal::invoke_mutex().try_lock();
    if (locked)
      internal::invoke_mutex().unlock();
  });
  probe.join();
  return locked;
}
}  // namespace

TEST(InvokeLockTest, TheGuardKeepsOtherTasksOutUntilItIsReleased) {
  {
    InvokeLock lock;
    EXPECT_FALSE(another_thread_can_lock());
    {
      InvokeLock nested;
    }
    // The refused nested lock must not have released the mutex.
    EXPECT_FALSE(another_thread_can_lock());
  }
  EXPECT_TRUE(another_thread_can_lock());
}

TEST(InvokeLockTest, ALockThatDoesNotWaitIsRefusedWhileAnotherTaskInvokes) {
  std::atomic<bool> held{false};
  std::atomic<bool> release{false};
  std::thread worker([&]() {
    InvokeLock lock;
    held = true;
    while (!release)
      std::this_thread::yield();
  });
  while (!held)
    std::this_thread::yield();
  {
    InvokeLock busy(false);  // returns instead of waiting
    EXPECT_FALSE(busy.acquired());
    EXPECT_FALSE(InvokeLock::held_by_current_task());
  }
  release = true;
  worker.join();
  InvokeLock free_lock(false);
  EXPECT_TRUE(free_lock.acquired());
  EXPECT_TRUE(InvokeLock::held_by_current_task());
}

}  // namespace esphome::tflite_invoke_lock::testing
