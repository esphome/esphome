#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "esphome/components/bluetooth_connection/relaxed_conn_params.h"

namespace esphome::bluetooth_connection::testing {

// Two FAST failures in a row open with MEDIUM; one is forgotten once a FAST link comes up
namespace {
constexpr uint64_t SCALE = 0x112233445566ULL;
constexpr uint64_t LOCK = 0xAABBCCDDEEFFULL;

void relax(RelaxedConnParams &params, uint64_t address) {
  params.fast_failed(address);
  params.fast_failed(address);
}
}  // namespace

TEST(RelaxedConnParams, TwoFailuresInARowRelax) {
  RelaxedConnParams params;
  EXPECT_FALSE(params.fast_failed(SCALE));
  EXPECT_FALSE(params.use_relaxed(SCALE));
  EXPECT_TRUE(params.fast_failed(SCALE));
  EXPECT_TRUE(params.use_relaxed(SCALE));
  EXPECT_FALSE(params.use_relaxed(LOCK));
}

TEST(RelaxedConnParams, ForgetRestoresFast) {
  RelaxedConnParams params;
  relax(params, SCALE);
  relax(params, LOCK);
  EXPECT_TRUE(params.forget(LOCK));
  EXPECT_FALSE(params.use_relaxed(LOCK));
  EXPECT_TRUE(params.use_relaxed(SCALE));
  EXPECT_FALSE(params.fast_failed(LOCK));  // the cycle starts again
  EXPECT_FALSE(params.forget(0x123ULL));   // unknown address: no effect
  EXPECT_TRUE(params.use_relaxed(SCALE));
}

TEST(RelaxedConnParams, ForgetAfterEvictionIsNoStrike) {
  RelaxedConnParams params;
  relax(params, SCALE);
  for (uint64_t i = 1; i <= RelaxedConnParams::MAX_ADDRESSES; i++)
    params.fast_failed(i);  // evicts SCALE while its MEDIUM open is in flight
  EXPECT_FALSE(params.forget(SCALE));
  EXPECT_FALSE(params.fast_failed(SCALE));  // two FAST failures again
  EXPECT_FALSE(params.use_relaxed(SCALE));
}

TEST(RelaxedConnParams, FastFailureKeepsAnotherSlotsRelaxedEntry) {
  RelaxedConnParams params;
  relax(params, SCALE);  // another slot relaxed it while this one was opening at FAST
  EXPECT_TRUE(params.fast_failed(SCALE));
  EXPECT_TRUE(params.use_relaxed(SCALE));
}

TEST(RelaxedConnParams, FastLinkForgetsOneFailure) {
  RelaxedConnParams params;
  params.fast_failed(LOCK);
  params.fast_connected(LOCK);
  EXPECT_FALSE(params.fast_failed(LOCK));
  EXPECT_FALSE(params.use_relaxed(LOCK));
}

TEST(RelaxedConnParams, FastLinkKeepsARelaxedEntry) {
  RelaxedConnParams params;
  relax(params, SCALE);  // another slot relaxed it while this one was opening at FAST
  params.fast_connected(SCALE);
  EXPECT_TRUE(params.use_relaxed(SCALE));
}

struct EvictionCase {
  const char *name;
  std::vector<uint64_t> removed;
  std::vector<uint64_t> added;
  std::vector<uint64_t> kept;
  std::vector<uint64_t> evicted;
};

class RelaxedConnParamsEviction : public ::testing::TestWithParam<EvictionCase> {};

TEST_P(RelaxedConnParamsEviction, KeepsInsertionOrder) {
  const EvictionCase &c = GetParam();
  RelaxedConnParams params;
  for (uint64_t i = 1; i <= RelaxedConnParams::MAX_ADDRESSES; i++)
    relax(params, i);
  for (uint64_t address : c.removed)
    params.forget(address);
  for (uint64_t address : c.added)
    relax(params, address);
  for (uint64_t address : c.kept)
    EXPECT_TRUE(params.use_relaxed(address)) << address;
  for (uint64_t address : c.evicted)
    EXPECT_FALSE(params.use_relaxed(address)) << address;
}

INSTANTIATE_TEST_SUITE_P(RelaxedConnParams, RelaxedConnParamsEviction,
                         ::testing::Values(EvictionCase{"OldestReplacedWhenFull", {}, {100}, {2, 3, 4, 100}, {1}},
                                           EvictionCase{"RemovalFreesASlot", {2}, {100}, {1, 3, 4, 100}, {2}},
                                           EvictionCase{
                                               "OldestRemainingReplaced", {1}, {100, 200}, {3, 4, 100, 200}, {1, 2}}),
                         [](const ::testing::TestParamInfo<EvictionCase> &info) { return info.param.name; });

}  // namespace esphome::bluetooth_connection::testing
