#pragma once

#if defined(USE_ESP32_VARIANT_ESP32H2) || defined(USE_ESP32_VARIANT_ESP32P4)

#include "esphome/core/component.h"
#include "esphome/core/string_ref.h"
#include "esphome/components/update/update_entity.h"
#include <array>
#include <string>

#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
#include "esphome/components/http_request/http_request.h"
#endif

namespace esphome::esp32_hosted {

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
#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
  // HTTP mode members
  http_request::HttpRequestComponent *http_request_parent_{nullptr};
  const char *source_url_{nullptr};  // literal from codegen
  std::string firmware_url_;

  // HTTP mode helpers
  /// Downloads the manifest on the device and applies its version
  bool fetch_manifest_(bool notify = true);
  /// Stores the URL and checksum of the newest usable version, and returns that version in best_version
  bool read_manifest_(std::string &best_version);
  /// Compares with the version that runs, then publishes; with notify, on_update_available may fire
  void apply_latest_version_(StringRef version, bool notify = true);
#ifdef USE_UPDATE_CLIENT_CHECK_MAX_VERSION
  /// Asks an API client to read the manifest, which saves this device the memory of an HTTPS download
  bool ask_client_(uint8_t asked, uint8_t retries = 0);
  /// Asks the client after the one that had no answer; without another the device downloads
  void ask_next_client_();
  bool client_check_running_ : 1 {false};
  bool client_check_restarted_ : 1 {false};  // this check already asked from the first client again
  uint8_t clients_asked_{0};
  uint8_t clients_moved_{0};         // APIServer::update_checkers_moved() when the last client was asked
  uint8_t client_check_request_{0};  // request_id of the latest request; an answer to another is ignored
#else
  uint8_t initial_check_remaining_{0};
#endif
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
