#pragma once

#include "esphome/components/ota/ota_backend_factory.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"

#include <memory>
#include <string>
#include <strings.h>
#include <utility>

#include "../http_request.h"

namespace esphome::http_request {

static const uint8_t MD5_SIZE = 32;

enum OtaHttpRequestError : uint8_t {
  OTA_MD5_INVALID = 0x10,
  OTA_BAD_URL = 0x11,
  OTA_CONNECTION_ERROR = 0x12,
};

/// True when both URLs have the same scheme, host and port (compared without case), so a patch from another
/// origin is fetched without the full image's credentials. Inline: compiled only into delta builds and tests.
inline bool same_origin(const std::string &a, const std::string &b) {
  auto origin_len = [](const std::string &url) {
    const size_t scheme_end = url.find("://");
    if (scheme_end == std::string::npos)
      return url.size();
    const size_t end = url.find_first_of("/?#", scheme_end + 3);
    return end == std::string::npos ? url.size() : end;
  };
  const size_t len = origin_len(a);
  return len == origin_len(b) && strncasecmp(a.c_str(), b.c_str(), len) == 0;
}

class OtaHttpRequestComponent final : public ota::OTAComponent, public Parented<HttpRequestComponent> {
 public:
#ifdef USE_OTA_PARTITIONS
  // On the main loop, before an update check task can be the first to read it
  void setup() override { ota::prime_running_app_position(); }
#endif
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  void set_md5_url(const std::string &md5_url);
  void set_md5(const std::string &md5) { this->get_request_().md5_expected = md5; }
  void set_password(const std::string &password);
  void set_url(const std::string &url);
  void set_username(const std::string &username);
#ifdef USE_OTA_DELTA
  void set_delta(const std::string &url, const std::string &md5) {
    Request &request = this->get_request_();
    request.delta_url = url;
    request.delta_md5 = md5;
  }
#endif

  std::string md5_computed() { return this->request_ != nullptr ? this->request_->md5_computed : std::string(); }
  std::string md5_expected() { return this->request_ != nullptr ? this->request_->md5_expected : std::string(); }

  void flash();

 protected:
  /// Allocated by the first setter, which only runs before a flash, and never freed, so a flash never loses it.
  struct Request {
    std::string md5_computed;
    std::string md5_expected;
    std::string md5_url;
    std::string password;
    std::string username;
    std::string url;
#ifdef USE_OTA_DELTA
    std::string delta_url;
    std::string delta_md5;
#endif
  };
  Request &get_request_();

  void cleanup_(ota::OTABackendPtr backend, const std::shared_ptr<HttpContainer> &container, bool abort_backend);
  // Only reached from flash(), which returns early while request_ is null
#ifdef USE_OTA_DELTA
  uint8_t do_ota_(bool delta = false);
#else
  uint8_t do_ota_();
#endif
  std::string get_url_with_auth_(const std::string &url);
  bool http_get_md5_();
  bool validate_url_(const std::string &url);

  std::unique_ptr<Request> request_;
  int status_ = -1;
  static const uint16_t HTTP_RECV_BUFFER = 256;  // the firmware GET chunk size
};

}  // namespace esphome::http_request
