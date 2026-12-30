#include "http_request_update.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include "esphome/core/application.h"

#include "esphome/components/json/json_util.h"
#include "esphome/components/network/util.h"

#ifdef USE_OTA_DELTA
#include "esphome/components/ota/ota_backend_esp_idf.h"

#include <esp_image_format.h>
#include <esp_partition.h>
#endif

namespace esphome::http_request {

ESPHOME_LOG_TAG(TAG, "http_request.update");

static constexpr size_t MAX_MANIFEST_SIZE = 32768;
static constexpr uint32_t INITIAL_CHECK_INTERVAL_MS = 10000;
#ifdef USE_UPDATE_CLIENT_CHECK
// Counted once the network is up: 5 minutes for Home Assistant to connect and check before the device downloads
static constexpr uint8_t INITIAL_CHECK_MAX_ATTEMPTS = 30;
#else
static constexpr uint8_t INITIAL_CHECK_MAX_ATTEMPTS = 6;
#endif

// Whether anything reads the release notes of the device's own download: an API client, MQTT or an automation
static constexpr bool KEEP_SUMMARY =
#if defined(USE_UPDATE_SUMMARY) || defined(USE_API)
    true;
#else
    false;
#endif

// Ends the manifest parse for a field it lacks; one string for every field
static bool missing_field(ManifestResult &result) {
  result.error_str = LOG_STR("Manifest is missing a required field");
  return false;
}

// One string for an install that failed, or could not start
static const LogString *install_failed() { return LOG_STR("Failed to install firmware"); }

// Makes a URL from the manifest absolute; one without http:// or https:// is relative to the manifest
static void resolve_url(std::string &url, const char *source_url) {
  if (url.empty() || url.starts_with("http://") || url.starts_with("https://"))
    return;
  const size_t source_len = strlen(source_url);
  size_t prefix_len;
  if (url[0] == '/') {
    // scheme and host, up to the first slash after "https://"
    const char *host_end = source_len > 8 ? strchr(source_url + 8, '/') : nullptr;
    prefix_len = host_end != nullptr ? host_end - source_url : source_len;
  } else {
    // directory of the manifest, up to and including its last slash
    const char *dir_end = strrchr(source_url, '/');
    prefix_len = dir_end != nullptr ? dir_end - source_url + 1 : 0;
  }
  url.insert(0, source_url, prefix_len);
}

// Completes a manifest's fields: the absolute firmware URL, and this build's version to compare with
static void finish_info(update::UpdateInfo &info, const char *source_url) {
  resolve_url(info.firmware_url, source_url);
#ifdef ESPHOME_PROJECT_VERSION
  info.current_version = ESPHOME_PROJECT_VERSION;
#else
  info.current_version = ESPHOME_VERSION;
#endif
}

void HttpRequestUpdate::setup() {
  ota::get_global_ota_callback()->add_global_state_listener(this);
  this->arm_boot_check_();
}

void HttpRequestUpdate::arm_boot_check_() {
  // Check periodically until network is ready
  if (this->get_update_interval() == SCHEDULER_DONT_RUN)
    return;
#ifndef USE_UPDATE_CLIENT_CHECK
  // Only if update interval is > total retry window to avoid redundant checks; with client checks always, so the
  // first poll waits for a client
  if (this->get_update_interval() <= INITIAL_CHECK_INTERVAL_MS * INITIAL_CHECK_MAX_ATTEMPTS)
    return;
#endif
  this->initial_check_remaining_ = INITIAL_CHECK_MAX_ATTEMPTS;
  // The retry makes the boot check; the first poll, staggered by its own random offset, could otherwise land
  // right after it and fetch the same manifest again
  this->arm_poller_(App.get_loop_component_start_time() + poll_deadline_interval(this->get_update_interval()));
  this->set_interval(INITIAL_CHECK_INTERVAL_ID, INITIAL_CHECK_INTERVAL_MS, [this]() { this->initial_check_(); });
}

void HttpRequestUpdate::initial_check_() {
#ifdef USE_UPDATE_CLIENT_CHECK
  if (!network::is_connected())
    return;
  const bool last = --this->initial_check_remaining_ == 0;
  if (this->check_running_() || this->state_ != update::UPDATE_STATE_UNKNOWN ||
      (!last && this->ask_checker_(ClientCheck::CLIENT_CHECK_FULL, 0))) {
    this->stop_initial_check_();
    return;
  }
  // Until the last attempt only a client checks, so Home Assistant has time to connect
  if (!last)
    return;
#else
  const bool last = --this->initial_check_remaining_ == 0;
  if (!network::is_connected()) {
    if (last)
      this->cancel_interval(INITIAL_CHECK_INTERVAL_ID);
    return;
  }
#endif
  this->check_(false);
}

void HttpRequestUpdate::on_ota_global_state(ota::OTAState state, float progress, uint8_t error,
                                            ota::OTAComponent *component) {
  if (component != this->ota_parent_)
    return;
  if (state == ota::OTAState::OTA_IN_PROGRESS) {
    if (this->state_ != update::UPDATE_STATE_INSTALLING)
      this->install_from_ = this->state_;  // another entity's install on the same OTA
    this->state_ = update::UPDATE_STATE_INSTALLING;
    this->update_info_.has_progress = true;
    this->update_info_.progress = progress;
    this->publish_state();
  } else if ((state == ota::OTAState::OTA_ABORT || state == ota::OTAState::OTA_ERROR) &&
             this->state_ == update::UPDATE_STATE_INSTALLING) {  // a failed flash, this entity's or another's
    this->state_ = this->install_from_;
    this->status_set_error(install_failed());
    this->publish_state();
  }
}

void HttpRequestUpdate::set_source_url(const char *source_url, size_t len) {
  // Copy before releasing, so a caller passing the current URL back in stays valid.
  char *copy = new char[len + 1];
  memcpy(copy, source_url, len);
  copy[len] = '\0';
  this->release_source_url_();
  this->source_url_ = copy;
  this->source_url_owned_ = true;
#ifdef USE_UPDATE_CLIENT_CHECK
  this->end_client_check_();  // an answer would be for the old manifest
  this->result_stale_ = true;
#endif
  const auto reason = std::exchange(this->manifest_request_, ManifestRequest::MANIFEST_REQUEST_NONE);
  if (reason != ManifestRequest::MANIFEST_REQUEST_NONE) {
    // The check, or the install that waits for it, continues with the new manifest
    this->request_parent_->cancel(this);
    this->request_manifest_(reason);
  }
}

void HttpRequestUpdate::release_source_url_() {
  if (this->source_url_owned_)
    delete[] this->source_url_;
  this->source_url_owned_ = false;
}

void HttpRequestUpdate::update() {
#ifdef USE_UPDATE_CLIENT_CHECK
  // The poller's first run, or component.update, comes during the initial check's wait for a client: ask one if one
  // is connected, else leave the first check to the initial check, which downloads at its last attempt
  if (this->initial_check_remaining_ != 0) {
    if (!this->check_running_() && network::is_connected() && this->ask_checker_(ClientCheck::CLIENT_CHECK_FULL, 0))
      this->stop_initial_check_();
    return;
  }
#endif
  this->check_(false);
}

void HttpRequestUpdate::check_(bool requested) {
  if (!network::is_connected()) {
    ESP_LOGD(TAG, "Network not connected, skipping update check");
    return;
  }
  this->stop_initial_check_();
  if (this->check_running_()) {
#ifdef USE_UPDATE_CLIENT_CHECK
    // A pending notes-only refresh becomes a full check: without an answer it asks on, then downloads. A request
    // during a poll's check makes it requested.
    if (this->client_check_ == ClientCheck::CLIENT_CHECK_NOTES_ONLY)
      this->client_check_ = ClientCheck::CLIENT_CHECK_FULL;
    if (this->client_check_ != ClientCheck::CLIENT_CHECK_IDLE)
      this->client_check_requested_ |= requested;
#endif
    ESP_LOGW(TAG, "Update check already in progress");
    return;
  }
#ifdef USE_UPDATE_CLIENT_CHECK
  // A poll with no client to show the result downloads nothing; a requested check (update.check) always gets one
  if (this->ask_checker_(ClientCheck::CLIENT_CHECK_FULL, 0)) {
    this->client_check_requested_ = requested;
    return;
  }
  if (!requested && !this->own_check_wanted_())
    return;
#endif
  this->request_manifest_(ManifestRequest::MANIFEST_REQUEST_CHECK);
}

void HttpRequestUpdate::stop_initial_check_() {
  this->initial_check_remaining_ = 0;
  this->cancel_interval(INITIAL_CHECK_INTERVAL_ID);
}

void HttpRequestUpdate::request_manifest_(ManifestRequest reason) {
  const bool requested = this->manifest_request_ != ManifestRequest::MANIFEST_REQUEST_NONE;
  this->manifest_request_ = std::max(this->manifest_request_, reason);
  if (requested)
    return;
  // NOLINTNEXTLINE(cppcoreguidelines-owning-memory) freed by REQUEST_EVENT_DESTROY
  this->request_parent_->submit(new PendingRequest(&HttpRequestUpdate::handle_request_event, this));
}

void HttpRequestUpdate::handle_request_event(PendingRequest *request, RequestEvent event) {
  auto *self = static_cast<HttpRequestUpdate *>(request->owner);
  switch (event) {
    case RequestEvent::REQUEST_EVENT_START:
      request->timeout = self->request_parent_->get_timeout();
      request->capture = true;
      request->capture_only_ok = true;
      request->buf_size = MAX_MANIFEST_SIZE;
      request->container = self->request_parent_->begin(self->source_url_, "GET", {}, {}, {}, request->timeout);
      break;
    case RequestEvent::REQUEST_EVENT_FINISH:
      self->finish_manifest_request_(request);
      break;
    case RequestEvent::REQUEST_EVENT_DESTROY:
      delete request;  // NOLINT(cppcoreguidelines-owning-memory)
      break;
    case RequestEvent::REQUEST_EVENT_ABANDON:
      self->manifest_request_ = ManifestRequest::MANIFEST_REQUEST_NONE;
      break;
  }
}

void HttpRequestUpdate::finish_manifest_request_(PendingRequest *request) {
  const bool received =
      !request->failed && request->container->status_code == HTTP_STATUS_OK && request->container->is_read_complete();
  // The connection is freed before the JSON is parsed, and the body before the manifest is applied: an install may
  // follow
  if (request->container != nullptr)
    request->container->end();
  request->container.reset();
  ManifestResult result;
  if (received) {
    this->parse_manifest_(request->buf, request->read_index, result);
  } else {
    result.error_str = LOG_STR("Failed to fetch manifest");
  }
  request->free_buffer();
  if (result.error_str != nullptr) {
    ESP_LOGE(TAG, "%s: %s", LOG_STR_ARG(result.error_str), this->source_url_);  // one line for every failure
  }
  this->apply_check_(result);
}

#ifdef USE_OTA_DELTA
bool HttpRequestUpdate::read_running_sha256_() {
  if (this->running_sha256_read_)
    return true;
  // The lock keeps a partition table update from freeing the descriptor
  ota::UpdateLock lock;
  const esp_partition_t *running_part = lock.try_acquire() ? ota::get_running_app_partition() : nullptr;
  esp_image_metadata_t metadata{};
  esp_err_t err = ESP_ERR_INVALID_STATE;
  if (running_part != nullptr) {
    // Not esp_partition_get_sha256(), which reads the whole image to check the hash; the update does that before it
    // applies a patch
    const esp_partition_pos_t pos{.offset = running_part->address, .size = running_part->size};
    err = esp_image_get_metadata(&pos, &metadata);
  }
  if (err == ESP_OK && !metadata.image.hash_appended)
    err = ESP_ERR_NOT_FOUND;
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Delta patches skipped: cannot read the running firmware's hash (%s)", esp_err_to_name(err));
    return false;
  }
  memcpy(this->running_sha256_, metadata.image_digest, sizeof(this->running_sha256_));
  this->running_sha256_read_ = true;
  return true;
}
#endif

void HttpRequestUpdate::parse_manifest_(const uint8_t *data, size_t len, ManifestResult &result) {
  const bool valid = json::parse_json(data, len, [this, &result](JsonObject root) -> bool {
    // A missing field fails the parse, which the caller logs
    const char *name = root[ESPHOME_F("name")].as<const char *>();
    const char *version = root[ESPHOME_F("version")].as<const char *>();
    JsonArray builds = root[ESPHOME_F("builds")].as<JsonArray>();
    if (name == nullptr || version == nullptr || builds.isNull())
      return missing_field(result);
    result.info.title = name;
    result.info.latest_version = version;

    for (auto build : builds) {
      // A build without a string chipFamily is for another device, as in the client's check
      const char *chip_family = build[ESPHOME_F("chipFamily")].as<const char *>();
      if (chip_family != nullptr && strcmp(chip_family, ESPHOME_VARIANT) == 0) {
        JsonObject ota = build[ESPHOME_F("ota")].as<JsonObject>();
        const char *path = ota[ESPHOME_F("path")].as<const char *>();
        const char *md5 = ota[ESPHOME_F("md5")].as<const char *>();
        if (path == nullptr || path[0] == '\0' || md5 == nullptr || md5[0] == '\0')
          return missing_field(result);
        result.info.firmware_url = path;
        result.info.md5 = md5;
        const char *summary = ota[ESPHOME_F("summary")].as<const char *>();
        if (KEEP_SUMMARY && summary != nullptr)
          result.info.summary = summary;
        if (const char *release_url = ota[ESPHOME_F("release_url")].as<const char *>())
          result.info.release_url = release_url;
#ifdef USE_OTA_DELTA
        // Null when missing or not an array; named so the loop does not iterate a temporary
        JsonArray deltas = ota[ESPHOME_F("delta")].as<JsonArray>();
        if (!deltas.isNull() && this->read_running_sha256_()) {
          for (JsonObject d : deltas) {
            const char *from_hex = d[ESPHOME_F("from_sha256")].as<const char *>();
            // as<std::string>() would pull in the JSON serializer
            const char *path = d[ESPHOME_F("path")].as<const char *>();
            const char *md5 = d[ESPHOME_F("md5")].as<const char *>();
            uint8_t from[sizeof(this->running_sha256_)];
            if (from_hex == nullptr || path == nullptr || md5 == nullptr || strlen(from_hex) != 2 * sizeof(from) ||
                !parse_hex(from_hex, from, sizeof(from))) {
              ESP_LOGW(TAG, "Skipping a malformed delta entry");
              continue;
            }
            if (memcmp(from, this->running_sha256_, sizeof(from)) == 0) {
              result.delta_url = path;
              result.delta_md5 = md5;
              break;
            }
          }
        }
#endif
        return true;
      }
    }
    result.error_str = LOG_STR("Manifest has no build for this chip");
    return false;
  });
  if (!valid) {
    if (result.error_str == nullptr)
      result.error_str = LOG_STR("Failed to parse manifest JSON");
    return;
  }
#ifdef USE_OTA_DELTA
  resolve_url(result.delta_url, this->source_url_);
#endif
  finish_info(result.info, this->source_url_);
}

void HttpRequestUpdate::apply_check_(ManifestResult &result) {
  const auto reason = std::exchange(this->manifest_request_, ManifestRequest::MANIFEST_REQUEST_NONE);
  const bool install = reason >= ManifestRequest::MANIFEST_REQUEST_INSTALL;
  // A check that ran while an install started is dropped; that install's own fetch decides
  const bool dropped = !install && this->state_ == update::UPDATE_STATE_INSTALLING;
  const LogString *error = result.error_str;
  if (error == nullptr && !dropped)
    this->update_info_ = std::move(result.info);
  if (error != nullptr)
    this->status_set_error(error);
  if (dropped)
    return;
  if (error == nullptr && install &&
      (reason == ManifestRequest::MANIFEST_REQUEST_INSTALL_FORCED || this->update_offered_())) {
    // Flash from the manifest the device just fetched; if that fails, the entity shows what this manifest offers
    this->install_from_ = this->update_offered_() ? update::UPDATE_STATE_AVAILABLE : update::UPDATE_STATE_NO_UPDATE;
    this->ota_parent_->set_md5(std::move(this->update_info_.md5));
    this->ota_parent_->set_url(this->update_info_.firmware_url);
    // On the next loop, out of the request queue: the reboot after the flash must still send what on_shutdown
    // automations request, and a reboot that finishes the queue must not start a flash
#ifdef USE_OTA_DELTA
    this->defer([this, delta_url = std::move(result.delta_url), delta_md5 = std::move(result.delta_md5)]() {
      this->ota_parent_->flash(delta_url, delta_md5);
    });
#else
    this->defer([this]() { this->ota_parent_->flash(); });
#endif
    return;
  }
  // A failed fetch, or nothing newer: the entity shows the error and the state before the install, or its real
  // state, once
  if (error != nullptr) {
    if (!install)
      return;
    this->state_ = this->install_from_;
    this->publish_state();
  } else {
    if (install) {
      ESP_LOGW(TAG, "Manifest offers no newer version; install skipped");  // explains the OTA_ERROR below
    }
    this->apply_();
  }
  // Then the listeners resume, with OTA_ERROR also when nothing newer was found: the wake word and media player
  // listeners resume only on it. The entity left INSTALLING above, so its own listener changes nothing.
  if (install)
    this->ota_parent_->abort_flash();
}

bool HttpRequestUpdate::update_offered_() const {
  const auto &info = this->update_info_;
  return !info.latest_version.empty() && info.latest_version != info.current_version;
}

void HttpRequestUpdate::apply_() {
#ifdef USE_UPDATE_CLIENT_CHECK
  this->result_stale_ = false;
#endif
  bool trigger_update_available = false;
  update::UpdateState new_state;
  if (!this->update_offered_()) {
    new_state = update::UPDATE_STATE_NO_UPDATE;
  } else {
    new_state = update::UPDATE_STATE_AVAILABLE;
    if (this->state_ != update::UPDATE_STATE_AVAILABLE) {
      trigger_update_available = true;
    }
  }

  if (this->update_info_.summary.empty())
    std::string().swap(this->update_info_.summary);  // a move from a short string keeps the old buffer
  this->state_ = new_state;

  this->status_clear_error();
  this->publish_state();

  if (trigger_update_available) {
    this->get_update_available_trigger()->trigger(this->update_info_);
  }
}

#ifdef USE_UPDATE_CLIENT_CHECK
void HttpRequestUpdate::on_client_check(const update::ClientCheckResult &result) {
  if (this->client_check_ == ClientCheck::CLIENT_CHECK_IDLE ||
      result.request_id != this->client_requester_.latest_request_id())
    return;  // already answered, never asked, or for an earlier request
  // The client could not check: the device downloads the manifest, out of the API connection's handler, unless only
  // the notes were asked for and the state is known. An answer would undo an install that started.
  const bool installing = this->state_ == update::UPDATE_STATE_INSTALLING;
  const bool failed = result.latest_version.empty();
  if (failed && !installing && this->client_check_ != ClientCheck::CLIENT_CHECK_NOTES_ONLY) {
    this->client_check_ = ClientCheck::CLIENT_CHECK_FAILED;
    this->wait_for_answer_(0);
    return;
  }
  this->end_client_check_();
  if (failed || installing)
    return;
  auto &info = this->update_info_;
  info.latest_version.assign(result.latest_version.c_str(), result.latest_version.size());
  info.title.assign(result.title.c_str(), result.title.size());
  // Only shown: an install fetches the manifest on the device and flashes from that
  info.firmware_url.assign(result.firmware_path.c_str(), result.firmware_path.size());
  info.md5.clear();
  info.release_url.assign(result.release_url.c_str(), result.release_url.size());
  info.summary.assign(result.summary.c_str(), this->keep_client_summary_() ? result.summary.size() : 0);
  info.has_progress = false;
  info.progress = 0;
  finish_info(info, this->source_url_);
  this->apply_();
}
#endif

void HttpRequestUpdate::perform(bool force) {
  if ((this->state_ != update::UPDATE_STATE_AVAILABLE && !force) ||
      this->manifest_request_ >= ManifestRequest::MANIFEST_REQUEST_INSTALL) {
    return;
  }

  // Listeners first, so BLE stops scanning and frees its memory, then the manifest, fetched on the device whatever
  // last showed the update, then the flash from it once the fetch ends (apply_check_). While another entity's
  // install on the same OTA component runs, this one does not start.
  if (!this->ota_parent_->begin_flash()) {
    ESP_LOGW(TAG, "%s", LOG_STR_ARG(install_failed()));  // the status below logs only when it was clear
    this->status_set_error(install_failed());
    return;
  }
  this->install_from_ = this->state_;
  this->state_ = update::UPDATE_STATE_INSTALLING;
  this->publish_state();
#ifdef USE_UPDATE_CLIENT_CHECK
  this->end_client_check_();  // an answer would not be installed
#endif
  // A download that already waits or runs serves the install too
  this->request_manifest_(force ? ManifestRequest::MANIFEST_REQUEST_INSTALL_FORCED
                                : ManifestRequest::MANIFEST_REQUEST_INSTALL);
}

}  // namespace esphome::http_request
