#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/key_collector/key_collector.h"

namespace esphome::key_collector::testing {

// A listener that clears the collector from inside the dispatch must not change the start key that later
// listeners get for that call.
TEST(KeyCollectorRepublish, LaterListenerKeepsTheStartKeyItWasCalledWith) {
  KeyCollector collector;
  collector.set_start_keys("*");
  collector.set_end_keys("#");
  collector.set_enabled(true);
  std::vector<uint8_t> seen;
  collector.add_on_progress_callback([&collector](const std::string & /*result*/, uint8_t start) {
    if (start != 0)
      collector.clear(false);
  });
  collector.add_on_progress_callback([&seen](const std::string & /*result*/, uint8_t start) { seen.push_back(start); });
  collector.send_key('*');
  EXPECT_EQ(seen, (std::vector<uint8_t>{'*'}));
}

}  // namespace esphome::key_collector::testing
