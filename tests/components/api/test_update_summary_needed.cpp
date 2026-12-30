#include "esphome/core/defines.h"
#if defined(USE_HOST) && defined(USE_UPDATE_CLIENT_CHECK)
#include <gtest/gtest.h>

#include <vector>

#include "api_test_peer.h"

namespace esphome::api::testing {

enum class Client : uint8_t { CLIENT_CHECKER, CLIENT_PLAIN, CLIENT_UNAUTHENTICATED };

struct SummaryCase {
  const char *name;
  std::vector<Client> clients;
  bool needed;
};

// Connects the given clients and asks whether the device must keep the release notes
class UpdateSummaryNeededTest : public ::testing::TestWithParam<SummaryCase> {
 protected:
  void TearDown() override { global_api_server = nullptr; }
};

TEST_P(UpdateSummaryNeededTest, NeededWhileAClientDoesNotCheck) {
  APIServer server;
  for (Client client : GetParam().clients) {
    ASSERT_NE(APITestPeer::connect(server, false, client == Client::CLIENT_CHECKER, nullptr,
                                   client != Client::CLIENT_UNAUTHENTICATED),
              nullptr);
  }
#ifdef USE_UPDATE_SUMMARY
  EXPECT_TRUE(server.update_summary_needed());  // MQTT or an automation reads the notes
#else
  EXPECT_EQ(server.update_summary_needed(), GetParam().needed);
#endif
}

// Only the checker asked gets the notes from its own check; a connection still in its hello reads nothing yet.
// With no client connected the device keeps them for whoever connects next.
INSTANTIATE_TEST_SUITE_P(
    Clients, UpdateSummaryNeededTest,
    ::testing::Values(SummaryCase{"NoClients", {}, true}, SummaryCase{"Checker", {Client::CLIENT_CHECKER}, false},
                      SummaryCase{"TwoCheckers", {Client::CLIENT_CHECKER, Client::CLIENT_CHECKER}, true},
                      SummaryCase{"Plain", {Client::CLIENT_PLAIN}, true},
                      SummaryCase{"PlainLast", {Client::CLIENT_CHECKER, Client::CLIENT_PLAIN}, true},
                      SummaryCase{"PlainFirst", {Client::CLIENT_PLAIN, Client::CLIENT_CHECKER}, true},
                      SummaryCase{"Unauthenticated", {Client::CLIENT_UNAUTHENTICATED, Client::CLIENT_CHECKER}, false},
                      SummaryCase{"OnlyUnauthenticated", {Client::CLIENT_UNAUTHENTICATED}, true}),
    [](const ::testing::TestParamInfo<SummaryCase> &info) { return info.param.name; });

}  // namespace esphome::api::testing
#endif  // USE_HOST && USE_UPDATE_CLIENT_CHECK
