#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "esphome/components/bluetooth_connection/relaxed_conn_params.h"

namespace esphome::bluetooth_connection::testing {

// A peripheral that fails to establish at FAST twice in a row opens with MEDIUM;
// a single failure (weak signal, busy radio) is forgotten once a FAST link comes up.
namespace {
constexpr uint64_t SCALE = 0x112233445566ULL;
constexpr uint64_t LOCK = 0xAABBCCDDEEFFULL;

void relax(RelaxedConnParams &params, uint64_t address) {
  params.establish_failed(address, false);
  params.establish_failed(address, false);
}
}  // namespace

TEST(RelaxedConnParams, TwoFailuresInARowRelax) {
  RelaxedConnParams params;
  EXPECT_EQ(params.establish_failed(SCALE, false), RelaxedStep::RELAXED_STEP_STRIKE);
  EXPECT_FALSE(params.use_relaxed(SCALE));
  EXPECT_EQ(params.establish_failed(SCALE, false), RelaxedStep::RELAXED_STEP_RELAXED);
  EXPECT_TRUE(params.use_relaxed(SCALE));
  EXPECT_FALSE(params.use_relaxed(LOCK));
}

TEST(RelaxedConnParams, FailingWhileRelaxedRestoresFast) {
  RelaxedConnParams params;
  relax(params, SCALE);
  EXPECT_EQ(params.establish_failed(SCALE, true), RelaxedStep::RELAXED_STEP_CLEARED);
  EXPECT_FALSE(params.use_relaxed(SCALE));
  EXPECT_EQ(params.establish_failed(SCALE, false), RelaxedStep::RELAXED_STEP_STRIKE);  // the cycle starts again
}

TEST(RelaxedConnParams, MediumFailureAfterEvictionIsNoStrike) {
  RelaxedConnParams params;
  relax(params, SCALE);
  for (uint64_t i = 1; i <= RelaxedConnParams::MAX_ADDRESSES; i++)
    params.establish_failed(i, false);  // evicts SCALE while its MEDIUM open is in flight
  EXPECT_EQ(params.establish_failed(SCALE, true), RelaxedStep::RELAXED_STEP_CLEARED);
  EXPECT_EQ(params.establish_failed(SCALE, false), RelaxedStep::RELAXED_STEP_STRIKE);  // two FAST failures again
  EXPECT_FALSE(params.use_relaxed(SCALE));
}

TEST(RelaxedConnParams, FastFailureKeepsAnotherSlotsRelaxedEntry) {
  RelaxedConnParams params;
  relax(params, SCALE);  // another slot relaxed it while this one was opening at FAST
  EXPECT_EQ(params.establish_failed(SCALE, false), RelaxedStep::RELAXED_STEP_RELAXED);
  EXPECT_TRUE(params.use_relaxed(SCALE));
}

TEST(RelaxedConnParams, FastLinkForgetsOneFailure) {
  RelaxedConnParams params;
  params.establish_failed(LOCK, false);
  params.fast_connected(LOCK);
  EXPECT_EQ(params.establish_failed(LOCK, false), RelaxedStep::RELAXED_STEP_STRIKE);
  EXPECT_FALSE(params.use_relaxed(LOCK));
}

TEST(RelaxedConnParams, ConnectingKeepsARelaxedEntry) {
  RelaxedConnParams params;
  relax(params, SCALE);
  params.fast_connected(SCALE);
  EXPECT_TRUE(params.use_relaxed(SCALE));
}

TEST(RelaxedConnParams, DropDuringDiscoveryRestoresFast) {
  RelaxedConnParams params;
  relax(params, SCALE);
  relax(params, LOCK);
  EXPECT_TRUE(params.discovery_ended_early(LOCK, true));
  EXPECT_FALSE(params.use_relaxed(LOCK));
  EXPECT_TRUE(params.use_relaxed(SCALE));
  EXPECT_FALSE(params.discovery_ended_early(LOCK, true));  // unknown address: no effect
}

TEST(RelaxedConnParams, FastEarlyEndKeepsAnotherSlotsRelaxedEntry) {
  RelaxedConnParams params;
  relax(params, SCALE);  // another slot relaxed it while this one was opening at FAST
  EXPECT_FALSE(params.discovery_ended_early(SCALE, false));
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
    params.discovery_ended_early(address, true);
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
