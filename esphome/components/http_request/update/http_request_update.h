#pragma once

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/version.h"

#include "esphome/components/http_request/http_request.h"
#include "esphome/components/http_request/ota/ota_http_request.h"
#include "esphome/components/update/update_entity.h"
#ifdef USE_UPDATE_CLIENT_CHECK
#include "esphome/components/api/update_check_requester.h"
#endif

namespace esphome::http_request {

namespace testing {
class HttpRequestUpdateTest;
}  // namespace testing

// What a downloaded manifest offers, complete before it replaces what the entity shows
struct ManifestResult {
  update::UpdateInfo info;
  const LogString *error_str{nullptr};  // set on failure, nullptr on success
#ifdef USE_OTA_DELTA
  std::string delta_url;
  std::string delta_md5;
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

#ifdef USE_OTA_DELTA
  uint8_t running_sha256_[32];  // Read at the first delta check
#endif
  uint8_t initial_check_remaining_{0};
  // Why the manifest is being downloaded, in rising order. An install waits for it, then flashes when it offers a newer
  // version, or whatever it offers.
  enum class ManifestRequest : uint8_t {
    MANIFEST_REQUEST_NONE,
    MANIFEST_REQUEST_CHECK,
    MANIFEST_REQUEST_INSTALL,
    MANIFEST_REQUEST_INSTALL_FORCED,
  };
  ManifestRequest manifest_request_{ManifestRequest::MANIFEST_REQUEST_NONE};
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
  static void handle_request_event(PendingRequest *request, RequestEvent event);
  /// Ends the download of the manifest and applies it
  void finish_manifest_request_(PendingRequest *request);
  /// Reads the manifest into result, or why it cannot be used
  void parse_manifest_(const uint8_t *data, size_t len, ManifestResult &result);
#ifdef USE_OTA_DELTA
  /// Reads the running firmware's hash into running_sha256_, once per boot
  bool read_running_sha256_();
#endif
  /// Applies a downloaded manifest, or its error, and flashes from it when an install waited for it
  void apply_check_(ManifestResult &result);
  /// Publishes the manifest now in update_info_, read by this device or by a client
  void apply_();
  /// update_info_ offers a version other than the one running
  bool update_offered_() const;
  /// Queues the device's own download of the manifest, or has the one that is queued serve this reason too
  void request_manifest_(ManifestRequest reason);
  bool check_running_() const {
#ifdef USE_UPDATE_CLIENT_CHECK
    if (this->client_check_ != ClientCheck::CLIENT_CHECK_IDLE)
      return true;
#endif
    return this->manifest_request_ != ManifestRequest::MANIFEST_REQUEST_NONE;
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
    this->client_check_requested_ = false;
    this->client_requester_.end();
  }
#endif

#ifdef USE_OTA_DELTA
  bool running_sha256_read_ : 1 {false};  // running_sha256_ holds the hash
#endif
  bool source_url_owned_ : 1 {false};  // source_url_ was copied by a run-time setter
#ifdef USE_UPDATE_CLIENT_CHECK
  // The pending check; client_check_requested_ is meaningful only while it is not idle
  ClientCheck client_check_ : 2 {ClientCheck::CLIENT_CHECK_IDLE};
  bool client_check_requested_ : 1 {false};  // update.check, which downloads when no checker answers
  bool result_stale_ : 1 {false};            // not a flag of the check: the source URL changed since the last result
  api::UpdateCheckRequester client_requester_;
#endif
  const char *source_url_{nullptr};
};

}  // namespace esphome::http_request
