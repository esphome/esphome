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

/// True when both URLs have the same scheme, host and port, ignoring case. Inline so only delta builds and
/// tests compile it.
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
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  void set_md5_url(const std::string &md5_url);
  void set_md5(const std::string &md5) { this->get_request_().md5_expected = md5; }
  void set_md5(std::string &&md5) { this->get_request_().md5_expected = std::move(md5); }
  void set_password(const std::string &password);
  void set_url(const std::string &url);
  void set_username(const std::string &username);

  std::string md5_computed() { return this->request_ != nullptr ? this->request_->md5_computed : std::string(); }
  std::string md5_expected() { return this->request_ != nullptr ? this->request_->md5_expected : std::string(); }

#ifdef USE_OTA_DELTA
  /// Tries the patch at delta_url (MD5 delta_md5) first when given, then the full image.
  void flash(const std::string &delta_url = {}, const std::string &delta_md5 = {});
#else
  void flash();
#endif
  /// Tells the OTA listeners an update starts, so they free memory before the caller fetches what the flash needs;
  /// flash() then does not tell them again. False, telling no one, while another update begun this way has not ended.
  bool begin_flash() {
#ifdef USE_OTA_STATE_LISTENER
    if (this->started_)
      return false;         // another update began and has not ended
    this->started_ = true;  // first, so a listener that begins another update is refused
    this->notify_state_(ota::OTA_STARTED, 0.0f, 0);
#endif
    return true;
  }
  /// Ends an update begun with begin_flash() that will not flash, with OTA_ERROR, the only end every listener resumes
  /// on
  void abort_flash(uint8_t error = ota::OTA_RESPONSE_ERROR_UNKNOWN) {
#ifdef USE_OTA_STATE_LISTENER
    this->started_ = false;
    this->notify_state_(ota::OTA_ERROR, 0.0f, error);
#endif
  }

 protected:
  /// Allocated by the first setter, which only runs before a flash, and never freed, so a flash never loses it.
  struct Request {
    std::string md5_computed;
    std::string md5_expected;
    std::string md5_url;
    std::string password;
    std::string username;
    std::string url;
  };
  Request &get_request_();

  void cleanup_(ota::OTABackendPtr backend, const std::shared_ptr<HttpContainer> &container, bool abort_backend);
  // Only reached from flash(), which returns early while request_ is null
#ifdef USE_OTA_DELTA
  // Downloads the patch at delta_url when given, else the full image
  uint8_t do_ota_(const std::string *delta_url = nullptr, const std::string *delta_md5 = nullptr);
#else
  uint8_t do_ota_();
#endif
  std::string get_url_with_auth_(const std::string &url);
  bool http_get_md5_();
  bool validate_url_(const std::string &url);

  std::unique_ptr<Request> request_;
  int status_ = -1;
#ifdef USE_OTA_STATE_LISTENER
  bool started_{false};  // begin_flash() told the listeners
#endif
  static const uint16_t HTTP_RECV_BUFFER = 256;  // the firmware GET chunk size
};

}  // namespace esphome::http_request
