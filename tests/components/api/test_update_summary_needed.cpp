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

  static bool summary_needed(std::initializer_list<uint16_t> minors) {
    if (minors.size() > MAX_API_CONNECTIONS) {
      ADD_FAILURE() << "more clients than MAX_API_CONNECTIONS";
      return false;
    }
    APIServer server;
    for (uint16_t minor : minors) {
      int fds[2];
      if (::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)
        ADD_FAILURE() << "socketpair failed";
      ::close(fds[1]);
      auto conn = std::make_unique<APIConnection>(std::make_unique<socket::Socket>(fds[0]), &server);
      conn->client_api_version_major_ = 1;
      conn->client_api_version_minor_ = minor;
      server.clients_[server.api_connection_count_++] = std::move(conn);
    }
    return server.update_summary_needed();
  }
};

TEST_F(UpdateSummaryNeededTest, NoClients) { EXPECT_FALSE(summary_needed({})); }

// One client each: the test build allows a single API connection
TEST_F(UpdateSummaryNeededTest, ClientThatReadsTheManifest) { EXPECT_FALSE(summary_needed({21})); }

TEST_F(UpdateSummaryNeededTest, OlderClientKeepsTheNotes) { EXPECT_TRUE(summary_needed({20})); }

}  // namespace esphome::api::testing
#endif  // USE_HOST && USE_UPDATE
