#pragma once
#include "esphome/core/defines.h"
#ifdef USE_HOST
#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <memory>

#include "esphome/components/api/api_connection.h"
#include "esphome/components/api/api_server.h"
#include "esphome/components/socket/socket.h"

namespace esphome::api::testing {

// Friend of APIServer and APIConnection: makes client connections without the hello exchange
class APITestPeer {
 public:
  // A client of API version 1.minor over loopback TCP. Its far end goes to peer_fd, or is closed when that is
  // nullptr. A client that was not started cannot send; subscribed marks it subscribed to states.
  static std::unique_ptr<APIConnection> make(APIServer &server, uint8_t minor, bool started = false,
                                             bool subscribed = false, int *peer_fd = nullptr) {
    int listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(addr);
    if (listen_fd < 0 || ::bind(listen_fd, reinterpret_cast<sockaddr *>(&addr), len) != 0 ||
        ::listen(listen_fd, 1) != 0 || ::getsockname(listen_fd, reinterpret_cast<sockaddr *>(&addr), &len) != 0) {
      ADD_FAILURE() << "listen failed";
      if (listen_fd >= 0)
        ::close(listen_fd);
      return nullptr;
    }
    int far_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (far_fd < 0 || ::connect(far_fd, reinterpret_cast<sockaddr *>(&addr), len) != 0) {
      ADD_FAILURE() << "connect failed";
      if (far_fd >= 0)
        ::close(far_fd);
      ::close(listen_fd);
      return nullptr;
    }
    int fd = ::accept(listen_fd, nullptr, nullptr);
    ::close(listen_fd);
    if (peer_fd != nullptr) {
      *peer_fd = far_fd;
    } else {
      ::close(far_fd);
    }
    auto conn = std::make_unique<APIConnection>(std::make_unique<socket::Socket>(fd), &server);
    if (started)
      conn->start();
    conn->client_api_version_major_ = 1;
    conn->client_api_version_minor_ = minor;
    conn->flags_.state_subscription = subscribed;
    return conn;
  }

  // As make(), and adds the client to the server's active clients
  static APIConnection *connect(APIServer &server, uint8_t minor, bool started = false, bool subscribed = false,
                                int *peer_fd = nullptr) {
    if (server.api_connection_count_ >= MAX_API_CONNECTIONS) {
      ADD_FAILURE() << "more clients than MAX_API_CONNECTIONS";
      return nullptr;
    }
    auto conn = make(server, minor, started, subscribed, peer_fd);
    if (conn == nullptr)
      return nullptr;
    auto *raw = conn.get();
    server.clients_[server.api_connection_count_++] = std::move(conn);
    return raw;
  }

  // Disconnects the client at index, as when its socket closes
  static void remove(APIServer &server, uint8_t index) { server.remove_client_(index); }
};

}  // namespace esphome::api::testing
#endif  // USE_HOST
