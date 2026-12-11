#include "esphome/core/defines.h"
#if defined(USE_HOST) && defined(USE_UPDATE)
#include <gtest/gtest.h>

#include <sys/socket.h>
#include <unistd.h>

#include <initializer_list>
#include <memory>

#include "esphome/components/api/api_connection.h"
#include "esphome/components/api/api_server.h"
#include "esphome/components/socket/socket.h"

namespace esphome::api::testing {

// Connects a client per given API minor version (major 1) and asks whether the device must keep the notes
class UpdateSummaryNeededTest : public ::testing::Test {
 protected:
  void TearDown() override { global_api_server = nullptr; }

  // A client of the given API minor version (major 1) on a socket pair, or nullptr if the pair fails
  static std::unique_ptr<APIConnection> make_client(APIServer &server, uint16_t minor) {
    int fds[2];
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
      ADD_FAILURE() << "socketpair failed";
      return nullptr;
    }
    ::close(fds[1]);
    auto conn = std::make_unique<APIConnection>(std::make_unique<socket::Socket>(fds[0]), &server);
    conn->client_api_version_major_ = 1;
    conn->client_api_version_minor_ = minor;
    return conn;
  }

  static bool summary_needed(std::initializer_list<uint16_t> minors) {
    if (minors.size() > MAX_API_CONNECTIONS) {
      ADD_FAILURE() << "more clients than MAX_API_CONNECTIONS";
      return false;
    }
    APIServer server;
    for (uint16_t minor : minors) {
      auto conn = make_client(server, minor);
      if (conn == nullptr)
        return false;
      server.clients_[server.api_connection_count_++] = std::move(conn);
    }
    return server.update_summary_needed();
  }

#ifndef USE_UPDATE_SUMMARY
  // Authenticates one client of the given API minor version; true if it queued the check of dropped notes
  static bool authentication_queues_recheck(uint16_t minor) {
    APIServer server;
    auto conn = make_client(server, minor);
    if (conn == nullptr)
      return false;
    conn->complete_authentication_();
    return server.cancel_defer(APIServer::UPDATE_RECHECK_ID);
  }
#endif
};

TEST_F(UpdateSummaryNeededTest, NoClients) { EXPECT_FALSE(summary_needed({})); }

TEST_F(UpdateSummaryNeededTest, ClientsThatReadTheManifest) { EXPECT_FALSE(summary_needed({21, 22})); }

TEST_F(UpdateSummaryNeededTest, OlderClientKeepsTheNotes) { EXPECT_TRUE(summary_needed({20})); }

// Any older client keeps the notes, wherever it sits in the client list
TEST_F(UpdateSummaryNeededTest, OlderClientLastKeepsTheNotes) { EXPECT_TRUE(summary_needed({21, 20})); }

TEST_F(UpdateSummaryNeededTest, OlderClientFirstKeepsTheNotes) { EXPECT_TRUE(summary_needed({20, 21})); }

#ifndef USE_UPDATE_SUMMARY
// A client that reads the notes from the device checks again the entities whose last check dropped them
TEST_F(UpdateSummaryNeededTest, OlderClientQueuesARecheck) { EXPECT_TRUE(authentication_queues_recheck(20)); }

TEST_F(UpdateSummaryNeededTest, ClientThatReadsTheManifestQueuesNothing) {
  EXPECT_FALSE(authentication_queues_recheck(21));
}
#endif

}  // namespace esphome::api::testing
#endif  // USE_HOST && USE_UPDATE
