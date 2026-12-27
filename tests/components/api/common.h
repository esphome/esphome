#pragma once
#ifdef USE_HOST
#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace esphome::api::testing {

// Connects a loopback TCP pair: device_fd is for the APIConnection, peer_fd is the test's end.
// Wrap the call in ASSERT_NO_FATAL_FAILURE; a failed connect would otherwise block in accept().
inline void open_loopback_pair(int &device_fd, int &peer_fd) {
  int listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
  ASSERT_GE(listen_fd, 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t len = sizeof(addr);
  ASSERT_EQ(::bind(listen_fd, reinterpret_cast<sockaddr *>(&addr), len), 0);
  ASSERT_EQ(::listen(listen_fd, 1), 0);
  ASSERT_EQ(::getsockname(listen_fd, reinterpret_cast<sockaddr *>(&addr), &len), 0);
  peer_fd = ::socket(AF_INET, SOCK_STREAM, 0);
  ASSERT_GE(peer_fd, 0);
  ASSERT_EQ(::connect(peer_fd, reinterpret_cast<sockaddr *>(&addr), len), 0);
  device_fd = ::accept(listen_fd, nullptr, nullptr);
  ::close(listen_fd);
  ASSERT_GE(device_fd, 0);
}

}  // namespace esphome::api::testing
#endif  // USE_HOST
