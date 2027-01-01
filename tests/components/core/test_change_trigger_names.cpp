#include <gtest/gtest.h>

#include "esphome/core/automation.h"

// A global named like the change helper, declared the way main.cpp declares YAML ids: at global scope,
// next to `using namespace esphome;`. This file only compiles if the two stay apart.
static int changed = 3;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

using namespace esphome;  // NOLINT(google-build-using-namespace)

TEST(ChangeTriggerNames, YamlIdsNamedLikeTheHelpersStayUsable) {
  int value = 0;
  // The form the generated filters use
  EXPECT_TRUE(esphome::internal::change_trigger::changed(value, 1));
  // Unqualified, as a lambda names an id
  EXPECT_EQ(changed, 3);
}
