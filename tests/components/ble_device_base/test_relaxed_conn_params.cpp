#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/ble_device_base/ble_client_state.h"

namespace esphome::ble_device_base::testing {

// A peripheral that never answers at the FAST interval gets the RELAXED range on
// its next attempt; one that fails either way, or needs FAST for discovery, goes
// back to FAST.
namespace {
constexpr uint64_t SCALE = 0x112233445566ULL;
constexpr uint64_t LOCK = 0xAABBCCDDEEFFULL;
}  // namespace

TEST(RelaxedConnParams, FailedEstablishRelaxesTheNextAttempt) {
  RelaxedConnParams params;
  EXPECT_FALSE(params.contains(SCALE));
  EXPECT_TRUE(params.establish_failed(SCALE));
  EXPECT_TRUE(params.contains(SCALE));
  EXPECT_FALSE(params.contains(LOCK));
}

TEST(RelaxedConnParams, FailingWhileRelaxedRestoresFast) {
  RelaxedConnParams params;
  params.establish_failed(SCALE);
  EXPECT_FALSE(params.establish_failed(SCALE));
  EXPECT_FALSE(params.contains(SCALE));
  EXPECT_TRUE(params.establish_failed(SCALE));  // and the cycle can start again
}

TEST(RelaxedConnParams, DropDuringDiscoveryRestoresFast) {
  RelaxedConnParams params;
  params.establish_failed(SCALE);
  params.establish_failed(LOCK);
  params.discovery_dropped(LOCK);
  EXPECT_FALSE(params.contains(LOCK));
  EXPECT_TRUE(params.contains(SCALE));
  params.discovery_dropped(LOCK);  // unknown address: no effect
  EXPECT_TRUE(params.contains(SCALE));
}

TEST(RelaxedConnParams, OldestEntryIsReplacedWhenFull) {
  RelaxedConnParams params;
  for (uint64_t i = 1; i <= RelaxedConnParams::MAX_ADDRESSES; i++)
    params.establish_failed(i);
  params.establish_failed(100);
  EXPECT_FALSE(params.contains(1));
  for (uint64_t i = 2; i <= RelaxedConnParams::MAX_ADDRESSES; i++)
    EXPECT_TRUE(params.contains(i));
  EXPECT_TRUE(params.contains(100));
}

TEST(RelaxedConnParams, RemovalKeepsTheOtherEntries) {
  RelaxedConnParams params;
  for (uint64_t i = 1; i <= RelaxedConnParams::MAX_ADDRESSES; i++)
    params.establish_failed(i);
  params.discovery_dropped(2);
  params.establish_failed(100);  // fills the freed slot, evicts nothing
  for (uint64_t i : {1ULL, 3ULL, 4ULL, 100ULL})
    EXPECT_TRUE(params.contains(i));
  EXPECT_FALSE(params.contains(2));
}

}  // namespace esphome::ble_device_base::testing
