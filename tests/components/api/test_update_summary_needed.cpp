#include "esphome/core/defines.h"
#if defined(USE_HOST) && defined(USE_UPDATE)
#include <gtest/gtest.h>

#include <initializer_list>

#include "api_test_peer.h"

namespace esphome::api::testing {

// Connects a client per given API minor version (major 1) and asks whether the device must keep the notes
class UpdateSummaryNeededTest : public ::testing::Test {
 protected:
  void TearDown() override { global_api_server = nullptr; }

  static bool summary_needed(std::initializer_list<uint8_t> minors) {
    APIServer server;
    for (uint8_t minor : minors) {
      if (APITestPeer::connect(server, minor) == nullptr)
        return false;
    }
    return server.update_summary_needed();
  }
};

TEST_F(UpdateSummaryNeededTest, NoClients) { EXPECT_FALSE(summary_needed({})); }

TEST_F(UpdateSummaryNeededTest, ClientsFromApi121) { EXPECT_FALSE(summary_needed({21, 22})); }

TEST_F(UpdateSummaryNeededTest, OlderClientKeepsTheNotes) { EXPECT_TRUE(summary_needed({20})); }

// Any older client keeps the notes, wherever it sits in the client list
TEST_F(UpdateSummaryNeededTest, OlderClientLastKeepsTheNotes) { EXPECT_TRUE(summary_needed({21, 20})); }

TEST_F(UpdateSummaryNeededTest, OlderClientFirstKeepsTheNotes) { EXPECT_TRUE(summary_needed({20, 21})); }

}  // namespace esphome::api::testing
#endif  // USE_HOST && USE_UPDATE
