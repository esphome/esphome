#pragma once

#if defined(USE_ESP32_VARIANT_ESP32C5) || defined(USE_ESP32_VARIANT_ESP32H2) || defined(USE_ESP32_VARIANT_ESP32P4)

#include "esphome/core/component.h"
#include "esphome/core/string_ref.h"
#include "esphome/components/update/update_entity.h"
#include <array>
#include <string>

#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
#include "esphome/components/http_request/http_request.h"
#endif
#ifdef USE_UPDATE_CLIENT_CHECK_MAX_VERSION
#include "esphome/components/api/update_check_requester.h"
#endif

namespace esphome::esp32_hosted {

#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
/// What the manifest on its way is for; a later value replaces an earlier one
enum class ManifestRequest : uint8_t {
  MANIFEST_REQUEST_NONE,
  MANIFEST_REQUEST_CHECK,
  MANIFEST_REQUEST_INSTALL,
  MANIFEST_REQUEST_INSTALL_FORCED,
};
#endif

class Esp32HostedUpdate final : public update::UpdateEntity, public PollingComponent {
 public:
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  void update() override { this->check(); }  // PollingComponent - delegates to check()
  void perform(bool force) override;
  void check() override;
#ifdef USE_UPDATE_CLIENT_CHECK_MAX_VERSION
  void on_client_check(const update::ClientCheckResult &result) override;
  void begin_client_check(uint8_t asked) override;
#endif

#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
  // HTTP mode setters
  void set_source_url(const char *url) { this->source_url_ = url; }
  void set_http_request_parent(http_request::HttpRequestComponent *parent) { this->http_request_parent_ = parent; }
#else
  // Embedded mode setters
  void set_firmware_data(const uint8_t *data) { this->firmware_data_ = data; }
  void set_firmware_size(size_t size) { this->firmware_size_ = size; }
  void set_firmware_sha256(const std::array<uint8_t, 32> &sha256) { this->firmware_sha256_ = sha256; }
#endif

 protected:
  /// Writes the offered firmware to the coprocessor, then restarts both
  void install_firmware_(bool force);
#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
  // HTTP mode members
  http_request::HttpRequestComponent *http_request_parent_{nullptr};
  const char *source_url_{nullptr};  // literal from codegen
  std::string firmware_url_;

  // HTTP mode helpers
  /// Requests the manifest from the http_request component's loop, unless it is on its way already; its version is
  /// applied, and an install goes on, once it is here
  void request_manifest_(ManifestRequest reason);
  static void handle_request_event(http_request::PendingRequest *request, http_request::RequestEvent event);
  /// Stores the URL and checksum of the newest usable version, and returns that version in best_version; data is
  /// nullptr when the download failed
  bool parse_manifest_(const uint8_t *data, size_t len, std::string &best_version);
  /// Compares with the version that runs, then publishes; with notify, on_update_available may fire
  void apply_latest_version_(StringRef version, bool notify = true);
#ifdef USE_UPDATE_CLIENT_CHECK_MAX_VERSION
  /// Asks an API client to read the manifest, which saves this device the memory of an HTTPS download
  bool ask_client_(uint8_t asked);
  /// Arms the timer for the client just asked; false when wait_ms is 0, as none was
  bool wait_for_client_(uint32_t wait_ms);
  /// Asks the client after the one that had no answer; without another the device downloads
  void ask_next_client_();
  void end_client_check_();
  api::UpdateCheckRequester client_requester_;
#else
  uint8_t initial_check_remaining_{0};
#endif
  ManifestRequest manifest_request_{ManifestRequest::MANIFEST_REQUEST_NONE};
  bool stream_firmware_to_coprocessor_();
#else
  // Embedded mode members
  const uint8_t *firmware_data_{nullptr};
  size_t firmware_size_{0};

  // Embedded mode helper
  bool write_embedded_firmware_to_coprocessor_();
#endif

  std::array<uint8_t, 32> firmware_sha256_{};
};

}  // namespace esphome::esp32_hosted

#endif
