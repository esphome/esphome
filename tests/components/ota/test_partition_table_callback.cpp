#include <gtest/gtest.h>

#include <string>

#include "esphome/components/ota/ota_backend.h"

namespace esphome::ota::testing {

TEST(OTAPartitionTableCallback, EveryCallbackRunsInOrder) {
  static std::string calls;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
  add_partition_table_callback([]() { calls += 'a'; });
  add_partition_table_callback([]() { calls += 'b'; });
  partition_table_callbacks.call();
  EXPECT_EQ(calls, "ab");
}

}  // namespace esphome::ota::testing
