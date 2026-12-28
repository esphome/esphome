#pragma once

#include <cctype>
#include <cstring>
#include <string>
#include <strings.h>

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include "esphome/components/http_request/http_request.h"
#include "esphome/components/http_request/ota/ota_http_request.h"
#include "esphome/components/update/update_entity.h"

#ifdef USE_ESP32
#include <freertos/FreeRTOS.h>
#endif

namespace esphome::http_request {

namespace testing {
class HttpRequestUpdateTest;
}  // namespace testing

class HttpRequestUpdate;

// One manifest check: handed from update() to the task and back to the main loop.
struct TaskResult {
  HttpRequestUpdate *update{nullptr};
  const char *source_url{nullptr};  // the URL this check reads, fixed before it starts
  update::UpdateInfo info;
  const LogString *error_str{nullptr};  // set on failure, nullptr on success
#ifdef USE_OTA_DELTA
  std::string delta_url;
  std::string delta_md5;
#endif
  bool owns_source_url{false};  // the check holds the buffer until it ends, see begin_check_()
};

class HttpRequestUpdate final : public update::UpdateEntity,
                                public PollingComponent,
                                public ota::OTAGlobalStateListener {
 public:
  void setup() override;
  void update() override;

  void perform(bool force) override;
  void check() override { this->update(); }

  ~HttpRequestUpdate() { this->release_source_url_(); }

  /// Codegen only: the config literal lives in flash for the life of the program, so it is kept by pointer.
  void set_source_url_static(const char *source_url) {
    this->release_source_url_();
    this->source_url_ = source_url;
  }
  /// Set the manifest URL at run time; the string is copied, so any storage may be passed.
  void set_source_url(const char *source_url) { this->set_source_url(source_url, strlen(source_url)); }
  void set_source_url(const std::string &source_url) { this->set_source_url(source_url.data(), source_url.size()); }
  void set_source_url(const char *source_url, size_t len);
  const char *get_source_url() const { return this->source_url_; }

  void set_request_parent(HttpRequestComponent *request_parent) { this->request_parent_ = request_parent; }
  void set_ota_parent(OtaHttpRequestComponent *ota_parent) { this->ota_parent_ = ota_parent; }

  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  void on_ota_global_state(ota::OTAState state, float progress, uint8_t error, ota::OTAComponent *component) override;

 protected:
  HttpRequestComponent *request_parent_;
  OtaHttpRequestComponent *ota_parent_;

  static void update_task(void *params);
  // Inline: emitted only where it is called (delta builds and the unit tests), so builds without delta keep dev's
  // own URL resolution and its size.
  static void merge_url(std::string &path, const char *source) {
    if (path.empty())
      return;
    if (strncasecmp(path.c_str(), "http://", 7) != 0 && strncasecmp(path.c_str(), "https://", 8) != 0) {
      // The manifest's query and fragment are not part of its host or directory
      const size_t source_len = strcspn(source, "?#");
      const char *host_end =
          source_len > 8 ? static_cast<const char *>(memchr(source + 8, '/', source_len - 8)) : nullptr;
      if (path[0] == '/') {
        // scheme and host, up to the first slash after "https://"
        path.insert(0, source, host_end != nullptr ? host_end - source : source_len);
      } else if (host_end == nullptr) {
        path.insert(0, 1, '/');
        path.insert(0, source, source_len);
      } else {
        // directory of the manifest, up to and including its last slash (host_end at the latest)
        const char *dir_end = source + source_len - 1;
        while (*dir_end != '/')
          dir_end--;
        path.insert(0, source, dir_end - source + 1);
      }
    }
    // validate_url_() accepts only a lower-case scheme
    if (strncasecmp(path.c_str(), "http", 4) == 0) {
      for (size_t i = 0; i < path.size() && path[i] != ':'; i++)
        path[i] = static_cast<char>(tolower(static_cast<unsigned char>(path[i])));
    }
  }
#ifdef USE_OTA_DELTA
  std::string delta_url_;
  std::string delta_md5_;
  uint8_t running_sha256_[32];  // The running app's hash, read on the update task at the first delta check
#endif
#ifdef USE_ESP32
  TaskResult *task_result_{nullptr};  // set while a check runs on the update task
#endif
  uint8_t initial_check_remaining_{0};

 private:
  friend class testing::HttpRequestUpdateTest;
  /// Arms the retry that makes the boot check once the network is up, and defers the first poll behind it
  void arm_boot_check_();
  void release_source_url_();
  // A check reads the URL it started with until it ends, on the update task or inline through an
  // automation it triggers. Ownership of that buffer moves to the check, so a set_source_url in the
  // meantime cannot free it; end_check_() hands it back or frees it on the main loop.
  void begin_check_(TaskResult *result);
  void end_check_(TaskResult *result);

  bool source_url_owned_{false};  // source_url_ was copied by a run-time setter; sits in the padding above
#ifdef USE_OTA_DELTA
  bool running_sha256_read_{false};  // running_sha256_ holds the hash
#endif
  const char *source_url_{nullptr};
};

}  // namespace esphome::http_request
