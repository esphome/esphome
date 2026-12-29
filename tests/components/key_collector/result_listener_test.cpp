#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/key_collector/key_collector.h"

namespace esphome::key_collector::testing {

// A result listener that disables the collector clears its start key; a later listener must still get the
// start key the result was collected with.
TEST(KeyCollectorResult, LaterListenerKeepsTheStartKey) {
  KeyCollector collector;
  collector.set_start_keys("*");
  collector.set_end_keys("#");
  collector.set_enabled(true);
  std::vector<uint8_t> seen;
  collector.add_on_result_callback([&collector](const std::string & /*result*/, uint8_t /*start*/, uint8_t /*end*/) {
    collector.set_enabled(false);
  });
  collector.add_on_result_callback(
      [&seen](const std::string & /*result*/, uint8_t start, uint8_t /*end*/) { seen.push_back(start); });
  for (uint8_t key : {'*', '1', '#'})
    collector.send_key(key);
  EXPECT_EQ(seen, (std::vector<uint8_t>{'*'}));
}

}  // namespace esphome::key_collector::testing
