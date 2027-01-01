#pragma once
#include "esphome/core/defines.h"
#ifdef USE_HOST
#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdint>
#include <memory>
#include <vector>

#include "esphome/components/api/api_connection.h"
#include "esphome/components/api/api_server.h"
#include "esphome/components/socket/socket.h"

namespace esphome::api::testing {

// Reads what the client at client_fd has received and calls on_frame(type, data, size) for each plaintext frame
template<typename F> void read_frames(int client_fd, F &&on_frame) {
  std::vector<uint8_t> data;
  uint8_t chunk[512];
  pollfd pfd{client_fd, POLLIN, 0};
  while (::poll(&pfd, 1, 100) > 0) {
    ssize_t n = ::recv(client_fd, chunk, sizeof(chunk), MSG_DONTWAIT);
    if (n <= 0)
      break;
    data.insert(data.end(), chunk, chunk + n);
  }
  size_t pos = 0;
  auto varint = [&]() {
    uint32_t value = 0;
    for (uint8_t shift = 0; pos < data.size(); shift += 7) {
      uint8_t byte = data[pos++];
      value |= static_cast<uint32_t>(byte & 0x7F) << shift;
      if ((byte & 0x80) == 0)
        break;
    }
    return value;
  };
  while (pos < data.size()) {
    EXPECT_EQ(data[pos++], 0);
    uint32_t size = varint();
    auto type = static_cast<uint16_t>(varint());
    if (pos + size > data.size()) {
      ADD_FAILURE() << "a frame was cut short";
      return;
    }
    on_frame(type, data.data() + pos, size);
    pos += size;
  }
}

// Friend of APIServer and APIConnection: makes client connections without the hello exchange
class APITestPeer {
 public:
  // A client over loopback TCP. Its far end goes to peer_fd, or is closed when that is
  // nullptr. A client that was not started cannot send. A checker set CLIENT_FEATURE_UPDATE_CHECKS in its hello.
  static std::unique_ptr<APIConnection> make(APIServer &server, bool started = false, bool checker = false,
                                             int *peer_fd = nullptr, bool authenticated = true) {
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
    conn->flags_.authenticated = authenticated;
#ifdef USE_UPDATE_CLIENT_CHECK
    conn->flags_.update_checks = checker;
#else
    (void) checker;
#endif
    return conn;
  }

  // As make(), and adds the client to the server's active clients
  static APIConnection *connect(APIServer &server, bool started = false, bool checker = false, int *peer_fd = nullptr,
                                bool authenticated = true) {
    if (server.api_connection_count_ >= MAX_API_CONNECTIONS) {
      ADD_FAILURE() << "more clients than MAX_API_CONNECTIONS";
      return nullptr;
    }
    auto conn = make(server, started, checker, peer_fd, authenticated);
    if (conn == nullptr)
      return nullptr;
    auto *raw = conn.get();
    server.clients_[server.api_connection_count_++] = std::move(conn);
    return raw;
  }

#ifdef USE_UPDATE_CLIENT_CHECK
  // As when an update checker leaves or moves in the client list
  static void move_update_checkers(APIServer &server) { server.update_checkers_moved_++; }
#endif

  // Lets a client made without starting it send, as when its full send buffer drains
  static void start(APIConnection &conn) {
    conn.flags_.remove = false;  // the failed sends of a client never started mark it for removal
    conn.start();
  }

  // Disconnects the client at index, as when its socket closes
  static void remove(APIServer &server, uint8_t index) { server.remove_client_(index); }

  // A message from the client, through the same dispatch as one read from the socket
  static void receive(APIConnection &conn, uint16_t message_type, const uint8_t *data, size_t size) {
    conn.read_message_(size, message_type, data);
  }

  // Queues a message about entity and sends the batch
  static void send_now(APIConnection &conn, EntityBase *entity, uint16_t message_type) {
    conn.schedule_message_(entity, message_type, 0);
    conn.process_batch_();
  }

  // The client's hello with the given client_features, which authenticates it
  static void hello(APIConnection &conn, uint32_t client_features) {
    HelloRequest msg;
    msg.api_version_major = 1;
    msg.api_version_minor = 21;
#ifdef USE_UPDATE_CLIENT_CHECK
    msg.client_features = client_features;
#else
    (void) client_features;
#endif
    conn.on_hello_request(msg);
  }
};

}  // namespace esphome::api::testing
#endif  // USE_HOST
