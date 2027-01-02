#include "ota_http_request.h"

#include <cctype>

#include "esphome/core/application.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include "esphome/components/md5/md5.h"
#include "esphome/components/watchdog/watchdog.h"

namespace esphome::http_request {

ESPHOME_LOG_TAG(TAG, "http_request.ota");

void OtaHttpRequestComponent::dump_config() { ESP_LOGCONFIG(TAG, "Over-The-Air updates via HTTP request"); };

OtaHttpRequestComponent::Request &OtaHttpRequestComponent::get_request_() {
  if (this->request_ == nullptr)
    this->request_ = make_unique<Request>();
  return *this->request_;
}

void OtaHttpRequestComponent::set_md5_url(const std::string &url) {
  if (!this->validate_url_(url)) {
    if (this->request_ != nullptr)
      this->request_->md5_url.clear();  // URL was not valid; prevent flashing until it is
    return;
  }
  Request &request = this->get_request_();
  request.md5_url = url;
  request.md5_expected.clear();  // to be retrieved later
}

void OtaHttpRequestComponent::set_url(const std::string &url) {
  if (!this->validate_url_(url)) {
    if (this->request_ != nullptr)
      this->request_->url.clear();  // URL was not valid; prevent flashing until it is
    return;
  }
  this->get_request_().url = url;
}

#ifdef USE_OTA_DELTA
void OtaHttpRequestComponent::flash(const std::string &delta_url, const std::string &delta_md5) {
#else
void OtaHttpRequestComponent::flash() {
#endif
#ifdef USE_OTA_STATE_LISTENER
  const bool started = std::exchange(this->started_, false);
#endif
  if (this->request_ == nullptr || this->request_->url.empty()) {
    ESP_LOGE(TAG, "URL not set; cannot start update");
#ifdef USE_OTA_STATE_LISTENER
    if (started)
      this->abort_flash(OTA_BAD_URL);  // begin_flash() stopped the listeners
#endif
    return;
  }

  ESP_LOGI(TAG, "Starting update");
#ifdef USE_OTA_STATE_LISTENER
  if (!started)
    this->notify_state_(ota::OTA_STARTED, 0.0f, 0);
#endif

#ifdef USE_OTA_DELTA
  uint8_t ota_status = ota::OTA_RESPONSE_ERROR_UNKNOWN;
  if (!delta_url.empty() && this->validate_url_(delta_url)) {
    ota_status = this->do_ota_(&delta_url, &delta_md5);
    // A refusal comes after the rebuilt image matched the full image's MD5, so the full image would be refused too
    if (ota_status != ota::OTA_RESPONSE_OK && ota_status != ota::OTA_RESPONSE_ERROR_SIGNATURE_INVALID &&
        ota_status != ota::OTA_RESPONSE_ERROR_VERSION_DOWNGRADE) {
      ESP_LOGW(TAG, "Delta update failed (%u): downloading the full image", ota_status);
      ota_status = this->do_ota_();
    }
  } else {
    ota_status = this->do_ota_();
  }
#else
  auto ota_status = this->do_ota_();
#endif

  switch (ota_status) {
    case ota::OTA_RESPONSE_OK:
#ifdef USE_OTA_STATE_LISTENER
      this->notify_state_(ota::OTA_COMPLETED, 100.0f, ota_status);
#endif
      App.safe_reboot();
      break;

    default:
#ifdef USE_OTA_STATE_LISTENER
      this->notify_state_(ota::OTA_ERROR, 0.0f, ota_status);
#endif
      this->request_->md5_computed.clear();  // will be reset at next attempt
      this->request_->md5_expected.clear();  // will be reset at next attempt
      break;
  }
}

void OtaHttpRequestComponent::cleanup_(ota::OTABackendPtr backend, const std::shared_ptr<HttpContainer> &container,
                                       bool abort_backend) {
  if (abort_backend) {
    ESP_LOGV(TAG, "Aborting OTA backend");
    backend->abort();
  }
  ESP_LOGV(TAG, "Aborting HTTP connection");
  container->end();
};

#ifdef USE_OTA_DELTA
uint8_t OtaHttpRequestComponent::do_ota_(const std::string *delta_url, const std::string *delta_md5) {
#else
uint8_t OtaHttpRequestComponent::do_ota_() {
#endif
  uint8_t buf[OtaHttpRequestComponent::HTTP_RECV_BUFFER + 1];
  static constexpr uint32_t PROGRESS_LOG_INTERVAL_MS = 1000;
  RateLimiter<PROGRESS_LOG_INTERVAL_MS> progress_log;
  uint32_t update_start_time = millis();
  md5::MD5Digest md5_receive;
  char md5_receive_str[33];

  if (this->request_->md5_expected.empty() && !this->http_get_md5_()) {
    return OTA_MD5_INVALID;
  }

  ESP_LOGD(TAG, "MD5 expected: %s", this->request_->md5_expected.c_str());

#ifdef USE_OTA_DELTA
  const bool delta = delta_url != nullptr;
  const std::string &url = delta ? *delta_url : this->request_->url;
  const std::string &download_md5 = delta ? *delta_md5 : this->request_->md5_expected;
  if (delta && (download_md5.size() != MD5_SIZE || this->request_->md5_expected.size() != MD5_SIZE)) {
    return OTA_MD5_INVALID;
  }
  // The stored credentials go only to the full image's own origin
  auto url_with_auth = !delta || same_origin(url, this->request_->url) ? this->get_url_with_auth_(url) : url;
#else
  auto url_with_auth = this->get_url_with_auth_(this->request_->url);
#endif
  if (url_with_auth.empty()) {
    return OTA_BAD_URL;
  }
  ESP_LOGVV(TAG, "url_with_auth: %s", url_with_auth.c_str());
#ifdef USE_OTA_DELTA
  ESP_LOGI(TAG, "Connecting to: %s%s", url.c_str(), delta ? LOG_STR_LITERAL(" (patch)") : LOG_STR_LITERAL(""));
#else
  ESP_LOGI(TAG, "Connecting to: %s", this->request_->url.c_str());
#endif

  auto container = this->parent_->get(url_with_auth);

  if (container == nullptr || container->status_code != HTTP_STATUS_OK) {
    if (container != nullptr)
      container->end();
    return OTA_CONNECTION_ERROR;
  }

  // we will compute MD5 on the fly for verification -- Arduino OTA seems to ignore it
  md5_receive.init();
  ESP_LOGV(TAG, "MD5Digest initialized, OTA backend begin");
  auto backend = ota::make_ota_backend();
#ifdef USE_OTA_DELTA
  auto error_code =
      backend->begin(container->content_length, delta ? ota::OTA_TYPE_UPDATE_APP_DELTA : ota::OTA_TYPE_UPDATE_APP);
#else
  auto error_code = backend->begin(container->content_length);
#endif
  if (error_code != ota::OTA_RESPONSE_OK) {
    ESP_LOGW(TAG, "backend->begin error: %d", error_code);
    // Nothing to abort: begin() failed, so no OTA handle was opened
    this->cleanup_(std::move(backend), container, /*abort_backend=*/false);
    return error_code;
  }

  // NOTE: HttpContainer::read() has non-BSD socket semantics - see http_request.h
  // Use http_read_loop_result() helper instead of checking return values directly
  uint32_t last_data_time = millis();
  const uint32_t read_timeout = this->parent_->get_timeout();

  while (container->get_bytes_read() < container->content_length) {
    // read a maximum of chunk_size bytes into buf. (real read size returned, or negative error code)
    int bufsize_or_error = container->read(buf, OtaHttpRequestComponent::HTTP_RECV_BUFFER);
    ESP_LOGVV(TAG, "bytes_read_ = %u, body_length_ = %u, bufsize_or_error = %i", container->get_bytes_read(),
              container->content_length, bufsize_or_error);

    // feed watchdog and give other tasks a chance to run
    App.feed_wdt();
    yield();

    auto result = http_read_loop_result(bufsize_or_error, last_data_time, read_timeout, container->is_read_complete());
    if (result == HttpReadLoopResult::RETRY)
      continue;
    // For non-chunked responses, COMPLETE is unreachable (loop condition checks bytes_read < content_length).
    // For chunked responses, the decoder sets content_length = bytes_read when the final chunk arrives,
    // which causes the loop condition to terminate. But COMPLETE can still be returned if the decoder
    // finishes mid-read, so this is needed for correctness.
    if (result == HttpReadLoopResult::COMPLETE)
      break;
    if (result != HttpReadLoopResult::DATA) {
      if (result == HttpReadLoopResult::TIMEOUT) {
        ESP_LOGE(TAG, "Timeout reading data");
      } else {
        ESP_LOGE(TAG, "Error reading data: %d", bufsize_or_error);
      }
      this->cleanup_(std::move(backend), container, /*abort_backend=*/true);
      return OTA_CONNECTION_ERROR;
    }

    // At this point bufsize_or_error > 0, so it's a valid size
    if (bufsize_or_error <= OtaHttpRequestComponent::HTTP_RECV_BUFFER) {
      // add read bytes to MD5
      md5_receive.add(buf, bufsize_or_error);

      // write bytes to OTA backend
      error_code = backend->write(buf, bufsize_or_error);
      if (error_code != ota::OTA_RESPONSE_OK) {
        // error code explanation available at
        // https://github.com/esphome/esphome/blob/dev/esphome/components/ota/ota_backend.h
        ESP_LOGE(TAG, "Error code (%02X) writing binary data to flash at offset %d and size %d", error_code,
                 container->get_bytes_read() - bufsize_or_error, container->content_length);
        this->cleanup_(std::move(backend), container, /*abort_backend=*/true);
        return error_code;
      }
    }

    if (progress_log.allow(millis()) || container->get_bytes_read() == container->content_length) {
      float percentage = container->get_bytes_read() * 100.0f / container->content_length;
      ESP_LOGD(TAG, "Progress: %0.1f%%", percentage);
#ifdef USE_OTA_STATE_LISTENER
      this->notify_state_(ota::OTA_IN_PROGRESS, percentage, 0);
#endif
    }
  }  // while

  ESP_LOGI(TAG, "Done in %.0f seconds", float(millis() - update_start_time) / 1000);

  // verify MD5 is as expected and act accordingly
  md5_receive.calculate();
  md5_receive.get_hex(md5_receive_str);
  this->request_->md5_computed = md5_receive_str;
#ifdef USE_OTA_DELTA
  if (strncmp(this->request_->md5_computed.c_str(), download_md5.c_str(), MD5_SIZE) != 0) {
#else
  if (strncmp(this->request_->md5_computed.c_str(), this->request_->md5_expected.c_str(), MD5_SIZE) != 0) {
#endif
    ESP_LOGE(TAG, "MD5 computed: %s - Aborting due to MD5 mismatch", this->request_->md5_computed.c_str());
    this->cleanup_(std::move(backend), container, /*abort_backend=*/true);
    return ota::OTA_RESPONSE_ERROR_MD5_MISMATCH;
  } else {
#ifdef USE_OTA_DELTA
    backend->set_update_md5(delta ? this->request_->md5_expected.c_str() : md5_receive_str);
#else
    backend->set_update_md5(md5_receive_str);
#endif
  }

  container->end();

  // feed watchdog and give other tasks a chance to run
  App.feed_wdt();
  yield();
  delay(100);  // NOLINT

  error_code = backend->end();
  if (error_code != ota::OTA_RESPONSE_OK) {
    ESP_LOGW(TAG, "Error ending update! error_code: %d", error_code);
    this->cleanup_(std::move(backend), container, /*abort_backend=*/true);
    return error_code;
  }

#ifdef USE_OTA_DELTA
  // end() verified the rebuilt image, so on_end sees its MD5, not the patch's
  if (delta) {
    this->request_->md5_computed = this->request_->md5_expected;
  }
#endif

  ESP_LOGI(TAG, "Update complete");
  return ota::OTA_RESPONSE_OK;
}

// URL-encode characters that are not unreserved per RFC 3986 section 2.3.
// This is needed for embedding userinfo (username/password) in URLs safely.
static std::string url_encode(const std::string &str) {
  std::string result;
  result.reserve(str.size());
  for (char c : str) {
    if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.' || c == '~') {
      result += c;
    } else {
      result += '%';
      result += format_hex_pretty_char((static_cast<uint8_t>(c) >> 4) & 0x0F);
      result += format_hex_pretty_char(static_cast<uint8_t>(c) & 0x0F);
    }
  }
  return result;
}

void OtaHttpRequestComponent::set_password(const std::string &password) {
  this->get_request_().password = url_encode(password);
}
void OtaHttpRequestComponent::set_username(const std::string &username) {
  this->get_request_().username = url_encode(username);
}

std::string OtaHttpRequestComponent::get_url_with_auth_(const std::string &url) {
  if (this->request_->username.empty() || this->request_->password.empty()) {
    return url;
  }

  auto start_char = url.find("://");
  if ((start_char == std::string::npos) || (start_char < 4)) {
    ESP_LOGE(TAG, "Incorrect URL prefix");
    return {};
  }

  ESP_LOGD(TAG, "Using basic HTTP authentication");

  start_char += 3;  // skip '://' characters
  auto url_with_auth = url.substr(0, start_char) + this->request_->username + ":" + this->request_->password + "@" +
                       url.substr(start_char);
  return url_with_auth;
}

bool OtaHttpRequestComponent::http_get_md5_() {
  if (this->request_->md5_url.empty()) {
    return false;
  }

  auto url_with_auth = this->get_url_with_auth_(this->request_->md5_url);
  if (url_with_auth.empty()) {
    return false;
  }

  ESP_LOGVV(TAG, "url_with_auth: %s", url_with_auth.c_str());
  ESP_LOGI(TAG, "Connecting to: %s", this->request_->md5_url.c_str());
  auto container = this->parent_->get(url_with_auth);
  if (container == nullptr) {
    ESP_LOGE(TAG, "Failed to connect to MD5 URL");
    return false;
  }
  size_t length = container->content_length;
  if (length == 0) {
    container->end();
    return false;
  }
  if (length < MD5_SIZE) {
    ESP_LOGE(TAG, "MD5 file must be %u bytes; %u bytes reported by HTTP server. Aborting", MD5_SIZE, length);
    container->end();
    return false;
  }

  this->request_->md5_expected.resize(MD5_SIZE);
  auto result = http_read_fully(container.get(), (uint8_t *) this->request_->md5_expected.data(), MD5_SIZE, MD5_SIZE,
                                this->parent_->get_timeout());
  container->end();

  if (result.status != HttpReadStatus::OK) {
    if (result.status == HttpReadStatus::TIMEOUT) {
      ESP_LOGE(TAG, "Timeout reading MD5");
    } else {
      ESP_LOGE(TAG, "Error reading MD5: %d", result.error_code);
    }
    return false;
  }
  return true;
}

bool OtaHttpRequestComponent::validate_url_(const std::string &url) {
  if ((url.length() < 8) || !url.starts_with("http") || (url.find("://") == std::string::npos)) {
    ESP_LOGE(TAG, "URL is invalid and/or must be prefixed with 'http://' or 'https://'");
    return false;
  }
  return true;
}

}  // namespace esphome::http_request
