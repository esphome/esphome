#pragma once
// Test-only fault injection: shut down the send side of every accepted API socket (local port 6053),
// so the next API write fails with ENOTCONN while the connection is still registered.
#include <lwip/sockets.h>
#include <cerrno>
#include "esphome/core/log.h"

namespace vacut {
inline int cut_api_send() {
  int n = 0;
  for (int fd = LWIP_SOCKET_OFFSET; fd < LWIP_SOCKET_OFFSET + CONFIG_LWIP_MAX_SOCKETS; fd++) {
    struct sockaddr_storage local{};
    socklen_t l = sizeof(local);
    if (lwip_getsockname(fd, (struct sockaddr *) &local, &l) != 0)
      continue;
    // sin_port sits at the same offset for IPv4 and IPv6
    uint16_t port = ntohs(((struct sockaddr_in *) &local)->sin_port);
    if (port != 6053)
      continue;
    struct sockaddr_storage peer{};
    l = sizeof(peer);
    if (lwip_getpeername(fd, (struct sockaddr *) &peer, &l) != 0)
      continue;
    if (lwip_shutdown(fd, SHUT_WR) != 0) {
      ESP_LOGE("vat", "CUT fd=%d shutdown failed errno=%d", fd, errno);
      continue;
    }
    ESP_LOGI("vat", "CUT fd=%d t=%u", fd, (unsigned) esphome::millis());
    n++;
  }
  return n;
}
}  // namespace vacut
