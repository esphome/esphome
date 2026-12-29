#pragma once

#include <cctype>
#include <cstring>
#include <string>
#include <strings.h>

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/version.h"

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
#ifndef USE_UPDATE_CLIENT_CHECK
  bool keep_summary{false};  // decided on the main loop by summary_needed()
#endif
};

class HttpRequestUpdate final : public update::UpdateEntity,
                                public PollingComponent,
                                public ota::OTAGlobalStateListener {
 public:
  void setup() override;
  void update() override;

  void perform(bool force) override;
  void check() override { this->check_(true); }
#ifdef USE_UPDATE_CLIENT_CHECK
  void on_client_check(const update::ClientCheckResult &result) override;
  void begin_client_check(uint8_t asked) override;
#endif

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
  // Inline so only delta builds and the unit tests emit it; other builds keep the original URL merge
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
  uint8_t running_sha256_[32];  // Read on the update task at the first delta check
#endif
#ifdef USE_ESP32
  TaskResult *task_result_{nullptr};  // set while a check runs on the update task
#endif
  uint8_t initial_check_remaining_{0};
  // perform() waits for its manifest fetch, then flashes when it offers a newer version, or whatever it offers
  enum class Install : uint8_t { INSTALL_NONE, INSTALL_NEWER, INSTALL_FORCED };
  Install install_{Install::INSTALL_NONE};
  update::UpdateState install_from_{update::UPDATE_STATE_UNKNOWN};  // the state an install started from

 private:
  friend class testing::HttpRequestUpdateTest;
  static constexpr uint32_t INITIAL_CHECK_INTERVAL_ID = 0;
#ifdef USE_UPDATE_CLIENT_CHECK
  static constexpr uint32_t CLIENT_CHECK_ID = 1;  // no answer: ask the next checker, then download the manifest
  enum class ClientCheck : uint8_t {
    CLIENT_CHECK_IDLE,        // no check waits for a client
    CLIENT_CHECK_FULL,        // without an answer the next checker is asked, then the device downloads
    CLIENT_CHECK_NOTES_ONLY,  // only the notes are asked for again; without an answer the check just ends
    CLIENT_CHECK_FAILED,      // a checker could not check; the device downloads next, out of the API handler
  };
#endif
  /// Arms the retry that makes the boot check once the network is up, and defers the first poll behind it
  void arm_boot_check_();
  void release_source_url_();
  void stop_initial_check_();
  void check_(bool requested);
  /// One attempt of the initial check, every INITIAL_CHECK_INTERVAL_MS until the network is up; with client checks,
  /// attempts count only once it is up
  void initial_check_();
  // A check reads the URL it started with until it ends, on the update task or inline through an
  // automation it triggers. Ownership of that buffer moves to the check, so a set_source_url in the
  // meantime cannot free it; end_check_() hands it back or frees it on the main loop.
  void begin_check_(TaskResult *result);
  void end_check_(TaskResult *result);
  /// Main loop: takes the result of a check, then frees it
  void apply_check_(TaskResult *result);
  /// Main loop: publishes the manifest now in update_info_, read by this device or by a client
  void apply_();
  /// update_info_ offers a version other than the one running
  bool update_offered_() const;
  /// Starts the device's own download of the manifest
  void fetch_();
  bool check_running_() const {
    bool running = false;
#ifdef USE_ESP32
    running = this->task_result_ != nullptr;
#endif
#ifdef USE_UPDATE_CLIENT_CHECK
    running = running || this->client_check_ != ClientCheck::CLIENT_CHECK_IDLE;
#endif
    return running;
  }
#ifdef USE_UPDATE_CLIENT_CHECK
  /// Asks the first update checker after the first `asked` ones to check the manifest, as the given kind of check;
  /// false, with the state unchanged, when none took it
  bool ask_checker_(ClientCheck check, uint8_t asked);
  /// Whether a client's answer keeps the release notes: something on the device reads them, or without automatic
  /// checks a client that reconnects could not get them back
  bool keep_client_summary_() const;
  /// Whether the device downloads the manifest itself when no checker answers
  bool own_check_wanted_() const;
  /// Waits for a client's answer; after the delay asks the next checker, or downloads the manifest
  void wait_for_answer_(uint32_t delay_ms);
  void client_check_timed_out_();
  /// Ends the pending check; its timer is left to run out, which then does nothing
  void end_client_check_() {
    this->client_check_ = ClientCheck::CLIENT_CHECK_IDLE;
    this->client_check_restarted_ = false;
    this->client_check_requested_ = false;
    this->client_check_retries_ = 0;
  }
#endif

  bool source_url_owned_{false};  // source_url_ was copied by a run-time setter; sits in the padding above
#ifdef USE_OTA_DELTA
  bool running_sha256_read_{false};  // running_sha256_ holds the hash
#endif
#ifdef USE_UPDATE_CLIENT_CHECK
  // The pending check and how far it got; the flags are meaningful only while it is not idle
  ClientCheck client_check_ : 2 {ClientCheck::CLIENT_CHECK_IDLE};
  uint8_t client_check_asked_ : 5 {0};       // checkers asked, at most MAX_API_CONNECTIONS
  bool client_check_restarted_ : 1 {false};  // the order of checkers was restarted, which happens once per check
  uint8_t client_check_retries_ : 5 {0};     // sends retried to a checker whose send buffer was full
  bool client_check_unsent_ : 1 {false};     // that checker's send buffer was full; it is sent again shortly
  bool client_check_requested_ : 1 {false};  // update.check, which downloads when no checker answers
  bool result_stale_ : 1 {false};            // not a flag of the check: the source URL changed since the last result
  uint8_t client_check_moved_{0};            // APIServer::update_checkers_moved() when the check asked
  uint8_t client_check_request_{0};          // request_id of the latest request; an answer to another is ignored
#endif
  const char *source_url_{nullptr};
};

}  // namespace esphome::http_request
