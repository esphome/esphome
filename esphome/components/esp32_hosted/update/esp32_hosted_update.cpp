#if defined(USE_ESP32_VARIANT_ESP32H2) || defined(USE_ESP32_VARIANT_ESP32P4)
#include "esp32_hosted_update.h"
#include "esphome/components/watchdog/watchdog.h"
#include "esphome/components/sha256/sha256.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include <esp_image_format.h>
#include <esp_app_desc.h>
#include <esp_hosted.h>
#include <esp_hosted_host_fw_ver.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <algorithm>

#ifdef USE_OTA_PARTITIONS
#include "esphome/components/ota/ota_backend_esp_idf.h"
#endif

#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
#include "esphome/components/http_request/http_request.h"
#include "esphome/components/json/json_util.h"
#include "esphome/components/network/util.h"
#endif

extern "C" {
#include <esp_hosted_ota.h>
}

namespace esphome::esp32_hosted {

ESPHOME_LOG_TAG(TAG, "esp32_hosted.update");

// The host rejects writes above its per-RPC payload limit before they reach the coprocessor
constexpr size_t CHUNK_SIZE = EH_HOST_CP_OTA_CHUNK_MAX;
// OTA begin blocks while the coprocessor erases its partition, end while it validates the image
constexpr uint32_t OTA_WDT_TIMEOUT_MS = 60000;
// A coprocessor that does not answer blocks the version request for the 5 s RPC timeout
constexpr uint32_t VERSION_WDT_TIMEOUT_MS = 15000;

static esp_err_t ota_end_guarded() {
  watchdog::WatchdogManager wdt(OTA_WDT_TIMEOUT_MS);
  return esp_hosted_slave_ota_end();  // NOLINT
}

#ifdef CONFIG_ESP_HOSTED_CP_TARGET_ESP32C5
// An ESP32-C5 that came with ESP-Hosted 2.x has its partition table at 0xc000. Firmware built for
// another offset, such as a stock 3.x build, does not start there.
static bool esp32c5_partition_table_at_risk(const update::UpdateInfo &info) {
  return info.current_version.starts_with("2.") && !info.latest_version.empty() &&
         !info.latest_version.starts_with("2.");
}

static void warn_esp32c5_partition_table(const update::UpdateInfo &info) {
  if (!esp32c5_partition_table_at_risk(info)) {
    return;
  }
  ESP_LOGW(TAG,
           "ESP32-C5 coprocessor on %s: firmware %s must be built for a partition table at 0xc000, or the "
           "coprocessor will not start again",
           info.current_version.c_str(), info.latest_version.c_str());
}
#endif

#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
// The manifest has an entry for each release and was 6 kB with 2026.12
constexpr size_t MAX_MANIFEST_SIZE = 32768;
// Interval/timeout IDs (uint32_t to avoid string comparison)
#ifdef USE_UPDATE_CLIENT_CHECK_MAX_VERSION
// Armed while a client's answer is awaited; without one the device downloads the manifest itself
constexpr uint32_t CLIENT_CHECK_TIMEOUT_ID = 0;
constexpr uint32_t INITIAL_CHECK_DELAY_MS = 60000;
#else
constexpr uint32_t INITIAL_CHECK_INTERVAL_ID = 0;
#endif
#endif

// Compile-time version string from esp_hosted_host_fw_ver.h macros
#define STRINGIFY_(x) #x
#define STRINGIFY(x) STRINGIFY_(x)
static const char *const ESP_HOSTED_VERSION_STR = STRINGIFY(ESP_HOSTED_VERSION_MAJOR_1) "." STRINGIFY(
    ESP_HOSTED_VERSION_MINOR_1) "." STRINGIFY(ESP_HOSTED_VERSION_PATCH_1);

#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
// Parse an integer from str, advancing ptr past the number
// Returns false if no digits were parsed
static bool parse_int(const char *&ptr, int &value) {
  char *end;
  value = static_cast<int>(strtol(ptr, &end, 10));
  if (end == ptr)
    return false;
  ptr = end;
  return true;
}

// Parse version string "major.minor.patch" into components
// Returns true if at least major.minor was parsed
static bool parse_version(const std::string &version_str, int &major, int &minor, int &patch) {
  major = minor = patch = 0;
  const char *ptr = version_str.c_str();

  if (!parse_int(ptr, major) || *ptr != '.')
    return false;
  ++ptr;
  if (!parse_int(ptr, minor))
    return false;
  if (*ptr == '.')
    parse_int(++ptr, patch);

  return true;
}

// Compare two versions, returns:
//  -1 if v1 < v2
//   0 if v1 == v2
//   1 if v1 > v2
static int compare_versions(int major1, int minor1, int patch1, int major2, int minor2, int patch2) {
  if (major1 != major2)
    return major1 < major2 ? -1 : 1;
  if (minor1 != minor2)
    return minor1 < minor2 ? -1 : 1;
  if (patch1 != patch2)
    return patch1 < patch2 ? -1 : 1;
  return 0;
}
#endif

void Esp32HostedUpdate::setup() {
  this->update_info_.title = "ESP32 Hosted Coprocessor";

  // Get coprocessor version
  esp_hosted_coprocessor_fwver_t ver_info;
  esp_err_t err;
  {
    watchdog::WatchdogManager wdt(VERSION_WDT_TIMEOUT_MS);
#ifndef USE_WIFI
    // If WiFi is not present, connect to the coprocessor
    esp_hosted_connect_to_slave();  // NOLINT
#endif
    err = esp_hosted_get_coprocessor_fwversion(&ver_info);
  }
  App.feed_wdt();
  if (err == ESP_OK) {
    // 16 bytes: "255.255.255" (11 chars) + null + safety margin
    char buf[16];
    snprintf(buf, sizeof(buf), "%" PRIu32 ".%" PRIu32 ".%" PRIu32, ver_info.major1, ver_info.minor1, ver_info.patch1);
    this->update_info_.current_version = buf;
  } else {
    this->update_info_.current_version = "unknown";
  }
  ESP_LOGD(TAG, "Coprocessor version: %s", this->update_info_.current_version.c_str());

#ifndef USE_ESP32_HOSTED_HTTP_UPDATE
  // Embedded mode: get image version from embedded firmware
  const int app_desc_offset = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
  if (this->firmware_size_ >= app_desc_offset + sizeof(esp_app_desc_t)) {
    esp_app_desc_t *app_desc = (esp_app_desc_t *) (this->firmware_data_ + app_desc_offset);
    if (app_desc->magic_word == ESP_APP_DESC_MAGIC_WORD) {
      ESP_LOGD(TAG,
               "ESP32 Hosted firmware:\n"
               "  Firmware version: %s\n"
               "  Project name: %s\n"
               "  Build date: %s\n"
               "  Build time: %s\n"
               "  IDF version: %s",
               app_desc->version, app_desc->project_name, app_desc->date, app_desc->time, app_desc->idf_ver);
      this->update_info_.latest_version = app_desc->version;
      if (this->update_info_.latest_version != this->update_info_.current_version) {
        this->state_ = update::UPDATE_STATE_AVAILABLE;
#ifdef CONFIG_ESP_HOSTED_CP_TARGET_ESP32C5
        warn_esp32c5_partition_table(this->update_info_);
#endif
      } else {
        this->state_ = update::UPDATE_STATE_NO_UPDATE;
      }
    } else {
      ESP_LOGW(TAG, "Invalid app description magic word: 0x%08" PRIx32 " (expected 0x%08" PRIx32 ")",
               app_desc->magic_word, static_cast<uint32_t>(ESP_APP_DESC_MAGIC_WORD));
      this->state_ = update::UPDATE_STATE_NO_UPDATE;
    }
  } else {
    ESP_LOGW(TAG, "Firmware too small to contain app description");
    this->state_ = update::UPDATE_STATE_NO_UPDATE;
  }

  // Publish state
  this->status_clear_error();
  this->publish_state();
  // Defer so the automation runs on the main loop after setup, not during App.setup()
  if (this->state_ == update::UPDATE_STATE_AVAILABLE && this->update_available_trigger_) {
    this->defer([this]() { this->update_available_trigger_->trigger(this->update_info_); });
  }
#elif defined(USE_UPDATE_CLIENT_CHECK_MAX_VERSION)
  // begin_client_check() asks a client when it connects; without one by then, check here
  const uint32_t interval = this->get_update_interval();
  // The first poll comes seconds after boot and would download before Home Assistant can connect
  if (this->is_poller_armed_()) {
    this->arm_poller_(App.get_loop_component_start_time() +
                      std::max(poll_deadline_interval(interval), INITIAL_CHECK_DELAY_MS));
  }
  if (interval > INITIAL_CHECK_DELAY_MS) {
    this->set_timeout(INITIAL_CHECK_DELAY_MS, [this]() {
      if (this->state_ == update::UPDATE_STATE_UNKNOWN)
        this->check();
    });
  }
#else
  // HTTP mode: check every 10s until network is ready (max 6 attempts)
  // Only if update interval is > 1 minute to avoid redundant checks
  if (this->get_update_interval() > 60000) {
    this->initial_check_remaining_ = 6;
    this->set_interval(INITIAL_CHECK_INTERVAL_ID, 10000, [this]() {
      bool connected = network::is_connected();
      if (--this->initial_check_remaining_ == 0 || connected) {
        this->cancel_interval(INITIAL_CHECK_INTERVAL_ID);
        if (connected) {
          this->check();
        }
      }
    });
  }
#endif
}

void Esp32HostedUpdate::dump_config() {
  ESP_LOGCONFIG(TAG,
                "ESP32 Hosted Update:\n"
                "  Host Library Version: %s\n"
                "  Coprocessor Version: %s\n"
                "  Latest Version: %s",
                ESP_HOSTED_VERSION_STR, this->update_info_.current_version.c_str(),
                this->update_info_.latest_version.c_str());
#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
  ESP_LOGCONFIG(TAG,
                "  Mode: HTTP\n"
                "  Source URL: %s",
                this->source_url_);
#else
  ESP_LOGCONFIG(TAG,
                "  Mode: Embedded\n"
                "  Firmware Size: %zu bytes",
                this->firmware_size_);
#endif
}

void Esp32HostedUpdate::check() {
#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
  if (!network::is_connected()) {
    ESP_LOGD(TAG, "Network not connected, skipping update check");
    return;
  }
  if (this->manifest_requested_)
    return;
#ifdef USE_UPDATE_CLIENT_CHECK_MAX_VERSION
  if (this->client_requester_.is_pending() || this->ask_client_(0))
    return;
#endif
  this->request_manifest_();
#endif
}

#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
#ifdef USE_UPDATE_CLIENT_CHECK_MAX_VERSION
bool Esp32HostedUpdate::wait_for_client_(uint32_t wait_ms) {
  if (wait_ms == 0)
    return false;
  this->set_timeout(CLIENT_CHECK_TIMEOUT_ID, wait_ms, [this]() { this->ask_next_client_(); });
  return true;
}

bool Esp32HostedUpdate::ask_client_(uint8_t asked) {
  return this->wait_for_client_(
      this->client_requester_.ask(this, this->source_url_, asked, /* want_summary= */ false, ESP_HOSTED_VERSION_STR));
}

void Esp32HostedUpdate::end_client_check_() {
  this->cancel_timeout(CLIENT_CHECK_TIMEOUT_ID);
  this->client_requester_.end();
}

void Esp32HostedUpdate::ask_next_client_() {
  if (this->wait_for_client_(this->client_requester_.ask_next(this, this->source_url_, /* want_summary= */ false,
                                                              /* retry_only= */ false, ESP_HOSTED_VERSION_STR)))
    return;
  this->end_client_check_();
  if (network::is_connected())  // else the next check tries again
    this->request_manifest_();
}

void Esp32HostedUpdate::begin_client_check(uint8_t asked) {
  // A client can connect before setup() has read the version to compare with; the first check asks it then
  if (asked != 0 && !this->update_info_.current_version.empty() && this->state_ == update::UPDATE_STATE_UNKNOWN &&
      !this->client_requester_.is_pending() && !this->manifest_requested_)
    this->ask_client_(asked - 1);
}

void Esp32HostedUpdate::on_client_check(const update::ClientCheckResult &result) {
  if (!this->client_requester_.is_pending() || result.request_id != this->client_requester_.latest_request_id())
    return;
  if (result.latest_version.empty()) {
    // The client could not check; go on out of the API connection's handler
    this->set_timeout(CLIENT_CHECK_TIMEOUT_ID, 0, [this]() { this->ask_next_client_(); });
    return;
  }
  this->end_client_check_();
  // The client sends no URL or checksum, so an install downloads the manifest
  this->firmware_url_.clear();
  this->apply_latest_version_(result.latest_version);
}
#endif

void Esp32HostedUpdate::apply_latest_version_(StringRef version, bool notify) {
#ifdef CONFIG_ESP_HOSTED_CP_TARGET_ESP32C5
  // update_info_ still holds the offer from the last check
  const bool was_warned = esp32c5_partition_table_at_risk(this->update_info_);
#endif
  this->update_info_.latest_version.assign(version.c_str(), version.size());
  const bool was_available = this->state_ == update::UPDATE_STATE_AVAILABLE;

  // Compare versions
  if (this->update_info_.latest_version.empty() ||
      this->update_info_.latest_version == this->update_info_.current_version) {
    this->state_ = update::UPDATE_STATE_NO_UPDATE;
  } else {
    this->state_ = update::UPDATE_STATE_AVAILABLE;
#ifdef CONFIG_ESP_HOSTED_CP_TARGET_ESP32C5
    if (!was_warned) {
      warn_esp32c5_partition_table(this->update_info_);
    }
#endif
  }

  this->update_info_.has_progress = false;
  this->update_info_.progress = 0.0f;
  this->status_clear_error();
  this->publish_state();
  if (notify && this->state_ == update::UPDATE_STATE_AVAILABLE && !was_available && this->update_available_trigger_) {
    this->update_available_trigger_->trigger(this->update_info_);
  }
}

void Esp32HostedUpdate::request_manifest_() {
  ESP_LOGD(TAG, "Fetching manifest");
  this->manifest_requested_ = true;
  // NOLINTNEXTLINE(cppcoreguidelines-owning-memory) freed by REQUEST_EVENT_DESTROY
  this->http_request_parent_->submit(new http_request::PendingRequest(&Esp32HostedUpdate::handle_request_event, this));
}

void Esp32HostedUpdate::handle_request_event(http_request::PendingRequest *request, http_request::RequestEvent event) {
  auto *self = static_cast<Esp32HostedUpdate *>(request->owner);
  switch (event) {
    case http_request::RequestEvent::REQUEST_EVENT_START:
      request->timeout = self->http_request_parent_->get_timeout();
      request->capture = true;
      request->buf_size = MAX_MANIFEST_SIZE;
      request->container = self->http_request_parent_->begin(self->source_url_, "GET", {}, {}, {}, request->timeout);
      break;
    case http_request::RequestEvent::REQUEST_EVENT_FINISH: {
      self->manifest_requested_ = false;
      const bool received = !request->failed && request->container->status_code == http_request::HTTP_STATUS_OK &&
                            request->container->is_read_complete();
      // The connection is freed before the JSON is parsed, and all of it before the version is applied:
      // on_update_available may start the install
      if (request->container != nullptr)
        request->container->end();
      request->container.reset();
      std::string version;
      const bool valid = self->parse_manifest_(received ? request->buf : nullptr, request->read_index, version);
      request->free_buffer();
      if (valid)
        self->apply_latest_version_(StringRef(version));
      break;
    }
    case http_request::RequestEvent::REQUEST_EVENT_DESTROY:
      delete request;  // NOLINT(cppcoreguidelines-owning-memory)
      break;
    case http_request::RequestEvent::REQUEST_EVENT_ABANDON:
      self->manifest_requested_ = false;
      break;
  }
}

bool Esp32HostedUpdate::fetch_manifest_blocking_() {
#ifdef USE_UPDATE_CLIENT_CHECK_MAX_VERSION
  this->end_client_check_();
#endif
  this->http_request_parent_->cancel(this);
  this->manifest_requested_ = false;

  ESP_LOGD(TAG, "Fetching manifest");
  RAMAllocator<uint8_t> allocator;
  uint8_t *data = nullptr;
  size_t size = MAX_MANIFEST_SIZE;
  size_t len = 0;
  bool received = false;
  auto container = this->http_request_parent_->get(this->source_url_);
  if (container != nullptr) {
    // A chunked response has no known length
    if (container->content_length != 0)
      size = std::min(size, container->content_length);
    if (container->status_code == http_request::HTTP_STATUS_OK)
      data = allocator.allocate(size);
    received = data != nullptr &&
               http_request::http_read_fully(container.get(), data, size, CHUNK_SIZE,
                                             this->http_request_parent_->get_timeout())
                       .status == http_request::HttpReadStatus::OK &&
               container->is_read_complete();
    len = container->get_bytes_read();
    container->end();
    container.reset();
  }
  std::string version;
  const bool valid = this->parse_manifest_(received ? data : nullptr, len, version);
  if (data != nullptr)
    allocator.deallocate(data, size);
  // Without on_update_available, whose automation could install a second time
  if (valid)
    this->apply_latest_version_(StringRef(version), false);
  return valid;
}

bool Esp32HostedUpdate::parse_manifest_(const uint8_t *data, size_t len, std::string &best_version) {
  if (data == nullptr) {
    ESP_LOGE(TAG, "Failed to fetch manifest from %s", this->source_url_);
    this->status_set_error(LOG_STR("Failed to fetch manifest"));
    return false;
  }

  // Parse JSON manifest
  // Format: {"versions": [{"version": "2.7.0", "url": "...", "sha256": "..."}]}
  // Only consider versions <= host library version to avoid compatibility issues
  bool valid = json::parse_json(data, len, [this, &best_version](JsonObject root) -> bool {
    if (!root["versions"].is<JsonArray>()) {
      ESP_LOGE(TAG, "Manifest does not contain 'versions' array");
      return false;
    }

    JsonArray versions = root["versions"].as<JsonArray>();
    if (versions.size() == 0) {
      ESP_LOGE(TAG, "Manifest 'versions' array is empty");
      return false;
    }

    // Find the highest version that is compatible with the host library
    // (version <= host version to avoid upgrading coprocessor ahead of host)
    int best_major = -1, best_minor = -1, best_patch = -1;
    std::string best_url, best_sha256;

    for (JsonObject entry : versions) {
      if (!entry["version"].is<const char *>() || !entry["url"].is<const char *>() ||
          !entry["sha256"].is<const char *>()) {
        continue;  // Skip malformed entries
      }

      std::string ver_str = entry["version"].as<std::string>();
      int major, minor, patch;
      if (!parse_version(ver_str, major, minor, patch)) {
        ESP_LOGW(TAG, "Failed to parse version: %s", ver_str.c_str());
        continue;
      }

      // Check if this version is compatible (not newer than host)
      if (compare_versions(major, minor, patch, ESP_HOSTED_VERSION_MAJOR_1, ESP_HOSTED_VERSION_MINOR_1,
                           ESP_HOSTED_VERSION_PATCH_1) > 0) {
        continue;
      }

      // Check if this is better than our current best
      if (best_major < 0 || compare_versions(major, minor, patch, best_major, best_minor, best_patch) > 0) {
        best_major = major;
        best_minor = minor;
        best_patch = patch;
        best_version = ver_str;
        best_url = entry["url"].as<std::string>();
        best_sha256 = entry["sha256"].as<std::string>();
      }
    }

    if (best_major < 0) {
      ESP_LOGW(TAG, "No compatible firmware version found (host is %s)", ESP_HOSTED_VERSION_STR);
      return false;
    }

    // Parse SHA256 hex string to bytes; a rejected manifest must not replace the stored offer
    std::array<uint8_t, 32> sha256;
    if (!parse_hex(best_sha256, sha256.data(), sha256.size())) {
      ESP_LOGE(TAG, "Invalid SHA256: %s", best_sha256.c_str());
      return false;
    }

    this->firmware_url_ = best_url;
    this->firmware_sha256_ = sha256;

    ESP_LOGD(TAG, "Best compatible version: %s", best_version.c_str());

    return true;
  });

  if (!valid) {
    ESP_LOGE(TAG, "Failed to parse manifest JSON");
    this->status_set_error(LOG_STR("Failed to parse manifest"));
    return false;
  }

  return true;
}

bool Esp32HostedUpdate::stream_firmware_to_coprocessor_() {
  ESP_LOGI(TAG, "Downloading firmware");

  auto container = this->http_request_parent_->get(this->firmware_url_);
  if (container == nullptr || container->status_code != 200) {
    ESP_LOGE(TAG, "Failed to fetch firmware");
    if (container != nullptr)
      container->end();
    this->status_set_error(LOG_STR("Failed to fetch firmware"));
    return false;
  }

  size_t total_size = container->content_length;
  ESP_LOGI(TAG, "Firmware size: %zu bytes", total_size);

  // Begin OTA on coprocessor
  esp_err_t err;
  {
    watchdog::WatchdogManager wdt(OTA_WDT_TIMEOUT_MS);
    err = esp_hosted_slave_ota_begin();  // NOLINT
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to begin OTA: %s", esp_err_to_name(err));
    container->end();
    this->status_set_error(LOG_STR("Failed to begin OTA"));
    return false;
  }

  // Stream firmware to coprocessor while computing SHA256
  // NOTE: HttpContainer::read() has non-BSD socket semantics - see http_request.h
  // Use http_read_loop_result() helper instead of checking return values directly
  sha256::SHA256 hasher;
  hasher.init();

  uint8_t buffer[CHUNK_SIZE];
  uint32_t last_data_time = millis();
  const uint32_t read_timeout = this->http_request_parent_->get_timeout();
  while (container->get_bytes_read() < total_size) {
    int read_or_error = container->read(buffer, sizeof(buffer));

    // Feed watchdog and give other tasks a chance to run
    App.feed_wdt();
    yield();

    auto result =
        http_request::http_read_loop_result(read_or_error, last_data_time, read_timeout, container->is_read_complete());
    if (result == http_request::HttpReadLoopResult::RETRY)
      continue;
    // Note: COMPLETE is currently unreachable since the loop condition checks bytes_read < content_length,
    // but this is defensive code in case chunked transfer encoding support is added in the future.
    if (result == http_request::HttpReadLoopResult::COMPLETE)
      break;
    if (result != http_request::HttpReadLoopResult::DATA) {
      if (result == http_request::HttpReadLoopResult::TIMEOUT) {
        ESP_LOGE(TAG, "Timeout reading firmware data");
      } else {
        ESP_LOGE(TAG, "Error reading firmware data: %d", read_or_error);
      }
      ota_end_guarded();
      container->end();
      this->status_set_error(LOG_STR("Download failed"));
      return false;
    }

    hasher.add(buffer, read_or_error);
    err = esp_hosted_slave_ota_write(buffer, read_or_error);  // NOLINT
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Failed to write OTA data: %s", esp_err_to_name(err));
      ota_end_guarded();
      container->end();
      this->status_set_error(LOG_STR("Failed to write OTA data"));
      return false;
    }
  }
  container->end();

  // Verify SHA256
  hasher.calculate();
  if (!hasher.equals_bytes(this->firmware_sha256_.data())) {
    ESP_LOGE(TAG, "SHA256 mismatch");
    ota_end_guarded();
    this->status_set_error(LOG_STR("SHA256 verification failed"));
    return false;
  }

  ESP_LOGI(TAG, "SHA256 verified successfully");
  return true;
}
#else
bool Esp32HostedUpdate::write_embedded_firmware_to_coprocessor_() {
  if (this->firmware_data_ == nullptr || this->firmware_size_ == 0) {
    ESP_LOGE(TAG, "No firmware data available");
    this->status_set_error(LOG_STR("No firmware data available"));
    return false;
  }

  // Verify SHA256 before writing
  sha256::SHA256 hasher;
  hasher.init();
  hasher.add(this->firmware_data_, this->firmware_size_);
  hasher.calculate();
  if (!hasher.equals_bytes(this->firmware_sha256_.data())) {
    ESP_LOGE(TAG, "SHA256 mismatch");
    this->status_set_error(LOG_STR("SHA256 verification failed"));
    return false;
  }

  ESP_LOGI(TAG, "Starting OTA update (%zu bytes)", this->firmware_size_);

  esp_err_t err;
  {
    watchdog::WatchdogManager wdt(OTA_WDT_TIMEOUT_MS);
    err = esp_hosted_slave_ota_begin();  // NOLINT
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to begin OTA: %s", esp_err_to_name(err));
    this->status_set_error(LOG_STR("Failed to begin OTA"));
    return false;
  }

  uint8_t chunk[CHUNK_SIZE];
  const uint8_t *data_ptr = this->firmware_data_;
  size_t remaining = this->firmware_size_;
  while (remaining > 0) {
    size_t chunk_size = std::min(remaining, static_cast<size_t>(CHUNK_SIZE));
    memcpy(chunk, data_ptr, chunk_size);
    err = esp_hosted_slave_ota_write(chunk, chunk_size);  // NOLINT
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Failed to write OTA data: %s", esp_err_to_name(err));
      ota_end_guarded();
      this->status_set_error(LOG_STR("Failed to write OTA data"));
      return false;
    }
    data_ptr += chunk_size;
    remaining -= chunk_size;
    App.feed_wdt();
  }

  return true;
}
#endif

void Esp32HostedUpdate::perform(bool force) {
#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
  // A check still waiting for its answer ends here, so the install goes by the current manifest
  bool need_manifest = this->manifest_requested_;
#ifdef USE_UPDATE_CLIENT_CHECK_MAX_VERSION
  // An offer that came from a client has no URL
  need_manifest |= this->client_requester_.is_pending() ||
                   (this->firmware_url_.empty() && (force || this->state_ == update::UPDATE_STATE_AVAILABLE));
#endif
  if (need_manifest && !this->fetch_manifest_blocking_())
    return;
#endif
  if (this->state_ != update::UPDATE_STATE_AVAILABLE && !force) {
    ESP_LOGW(TAG, "Update not available");
    return;
  }

#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
  if (this->firmware_url_.empty()) {
    ESP_LOGW(TAG, "No firmware URL available, run check first");
    return;
  }
#endif

#ifdef CONFIG_ESP_HOSTED_CP_TARGET_ESP32C5
  warn_esp32c5_partition_table(this->update_info_);
#endif

  update::UpdateState prev_state = this->state_;
  this->state_ = update::UPDATE_STATE_INSTALLING;
  this->update_info_.has_progress = false;
  this->publish_state();

#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
  if (!this->stream_firmware_to_coprocessor_())
#else
  if (!this->write_embedded_firmware_to_coprocessor_())
#endif
  {
    this->state_ = prev_state;
    this->publish_state();
    return;
  }

  esp_err_t end_err = ota_end_guarded();
  if (end_err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to end OTA: %s", esp_err_to_name(end_err));
    this->state_ = prev_state;
    this->status_set_error(LOG_STR("Failed to end OTA"));
    this->publish_state();
    return;
  }

  // Update state
  ESP_LOGI(TAG, "OTA update successful");
  this->state_ = update::UPDATE_STATE_NO_UPDATE;
  this->status_clear_error();
  this->publish_state();

#ifdef USE_OTA_ROLLBACK
  // Mark the host partition as valid before rebooting, in case the safe mode
  // timer hasn't expired yet.
#ifdef USE_OTA_PARTITIONS
  // After a partition table update it would mark the new boot slot
  if (!ota::partitions_unloaded())
    esp_ota_mark_app_valid_cancel_rollback();
#else
  esp_ota_mark_app_valid_cancel_rollback();
#endif
#endif

  // Give the state publish time to reach the API clients, then restart both sides
  ESP_LOGI(TAG, "Restarting in 1 second");
  this->set_timeout(1000, []() {
    // Shut the host down while the coprocessor still answers; activate makes it
    // reboot itself 500 ms later
    App.safe_shutdown(TEARDOWN_TIMEOUT_REBOOT_MS);
    esp_err_t err = esp_hosted_slave_ota_activate();  // NOLINT
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Failed to activate OTA: %s", esp_err_to_name(err));
    }
    // esp_wifi_remote registers esp_wifi_stop with esp_restart; that RPC to the
    // rebooting coprocessor blocks until the task watchdog fires
    esp_unregister_shutdown_handler(reinterpret_cast<shutdown_handler_t>(esp_wifi_stop));
    arch_restart();
  });
}

}  // namespace esphome::esp32_hosted
#endif
