#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "esphome/core/defines.h"

#if defined(USE_IMPROV_SERIAL) || defined(USE_IMPROV_BLE) || defined(USE_HOST)  // host: unit tests
#include <improv.h>

#include "esphome/core/helpers.h"

namespace esphome::improv_base {

// command + data length + trailing byte
static constexpr size_t RPC_RESPONSE_OVERHEAD = 3;

/** One network of a GET_WIFI_NETWORKS response: SSID, RSSI and security text.
 *
 * The transports differ only in the security text: Improv serial sends "YES" or "NO", Improv BLE the security type.
 * auth must stay valid until add_to() returns. Templated on the scan result for host tests.
 */
class WiFiNetworkEntry {
 public:
  template<typename Scan>
  WiFiNetworkEntry(const Scan &scan, const char *auth)
      : ssid_(scan.get_ssid().c_str()),
        auth_(auth),
        ssid_len_(scan.get_ssid().size()),
        auth_len_(strlen(auth)),
        rssi_len_(int8_to_str(this->rssi_, scan.get_rssi()) - this->rssi_) {}

  /// Bytes the entry adds to a response: a length byte and the text of each string.
  size_t size() const { return 3 + this->ssid_len_ + this->rssi_len_ + this->auth_len_; }

  void add_to(improv::RpcResponseBuilder &builder) const {
    builder.add_string(this->ssid_, this->ssid_len_);
    builder.add_string(this->rssi_, this->rssi_len_);
    builder.add_string(this->auth_, this->auth_len_);
  }

 protected:
  const char *ssid_;
  const char *auth_;
  size_t ssid_len_;
  size_t auth_len_;
  size_t rssi_len_;
  char rssi_[4];  // "-128", not terminated
};

}  // namespace esphome::improv_base
#endif
