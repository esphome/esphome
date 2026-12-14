#include "esphome/core/defines.h"
#if defined(USE_HOST) && defined(USE_UPDATE_CLIENT_CHECK)
#include <gtest/gtest.h>

#include <initializer_list>

#include "api_test_peer.h"

namespace esphome::api::testing {

enum class Client : uint8_t { CLIENT_CHECKER, CLIENT_PLAIN, CLIENT_UNAUTHENTICATED };

// Connects the given clients and asks whether the device must keep the release notes
class UpdateSummaryNeededTest : public ::testing::Test {
 protected:
  void TearDown() override { global_api_server = nullptr; }

  static bool summary_needed(std::initializer_list<Client> clients) {
    APIServer server;
    for (Client client : clients) {
      if (APITestPeer::connect(server, 21, false, client == Client::CLIENT_CHECKER, nullptr,
                               client != Client::CLIENT_UNAUTHENTICATED) == nullptr)
        return false;
    }
    return server.update_summary_needed();
  }
};

TEST_F(UpdateSummaryNeededTest, NoClients) { EXPECT_FALSE(summary_needed({})); }

// A checker gets the notes from its own check
TEST_F(UpdateSummaryNeededTest, Checkers) {
  EXPECT_FALSE(summary_needed({Client::CLIENT_CHECKER, Client::CLIENT_CHECKER}));
}

TEST_F(UpdateSummaryNeededTest, ClientThatDoesNotCheck) { EXPECT_TRUE(summary_needed({Client::CLIENT_PLAIN})); }

// Any such client keeps the notes, wherever it sits in the client list
TEST_F(UpdateSummaryNeededTest, ClientThatDoesNotCheckLast) {
  EXPECT_TRUE(summary_needed({Client::CLIENT_CHECKER, Client::CLIENT_PLAIN}));
}

TEST_F(UpdateSummaryNeededTest, ClientThatDoesNotCheckFirst) {
  EXPECT_TRUE(summary_needed({Client::CLIENT_PLAIN, Client::CLIENT_CHECKER}));
}

// A connection still in its hello reads nothing yet
TEST_F(UpdateSummaryNeededTest, UnauthenticatedClient) {
  EXPECT_FALSE(summary_needed({Client::CLIENT_UNAUTHENTICATED, Client::CLIENT_CHECKER}));
}

}  // namespace esphome::api::testing
#endif  // USE_HOST && USE_UPDATE_CLIENT_CHECK
