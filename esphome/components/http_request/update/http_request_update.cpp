#include "http_request_update.h"

#include <cstring>
#include <utility>

#include "esphome/core/application.h"

#include "esphome/components/json/json_util.h"
#include "esphome/components/network/util.h"

#ifdef USE_OTA_DELTA
#include "esphome/components/ota/ota_backend_esp_idf.h"

#include <esp_partition.h>
#endif

namespace esphome::http_request {

// The update function runs in a task only on ESP32s.
#ifdef USE_ESP32
// vTaskDelete doesn't return, but clang-tidy doesn't know that
#define UPDATE_RETURN \
  do { \
    vTaskDelete(nullptr); \
    __builtin_unreachable(); \
  } while (0)
#else
#define UPDATE_RETURN return
#endif

ESPHOME_LOG_TAG(TAG, "http_request.update");

static const size_t MAX_READ_SIZE = 256;
static constexpr uint32_t INITIAL_CHECK_INTERVAL_MS = 10000;
#ifdef USE_UPDATE_CLIENT_CHECK
// Counted once the network is up: 5 minutes for Home Assistant to connect and check before the device downloads
static constexpr uint8_t INITIAL_CHECK_MAX_ATTEMPTS = 30;
#else
static constexpr uint8_t INITIAL_CHECK_MAX_ATTEMPTS = 6;
#endif

#ifndef USE_UPDATE_CLIENT_CHECK
// Whether a check keeps the release notes; with client checks, see APIServer::update_summary_needed()
static bool summary_needed() {
#if defined(USE_UPDATE_SUMMARY) || defined(USE_API)
  return true;  // with api but no client checks, as with a custom CA, API clients read the notes from the device
#else
  return false;
#endif
}
#endif

// Ends the manifest parse for a field it lacks; one string for every field
static bool missing_field(TaskResult *result) {
  result->error_str = LOG_STR("Manifest is missing a required field");
  return false;
}

// One string for an install that failed, or could not start
static const LogString *install_failed() { return LOG_STR("Failed to install firmware"); }

#ifdef USE_OTA_DELTA
// Resolves a URL relative to the manifest at source_url
static void merge_url(std::string &url, const char *source_url) {
  const char *path = url.c_str();
  if (path[0] != '\0' && strncmp(path, "http://", 7) != 0 && strncmp(path, "https://", 8) != 0) {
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
}
#endif

// Completes a downloaded manifest's fields: the firmware URL relative to the manifest, and this build's version
static void finish_info(update::UpdateInfo &info, const char *source_url) {
#ifdef USE_OTA_DELTA
  merge_url(info.firmware_url, source_url);
#else
  // merge_url() written out: calling it changes the code of update_task(), which inlines this
  const char *url = info.firmware_url.c_str();
  if (url[0] != '\0' && strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0) {
    const size_t source_len = strlen(source_url);
    size_t prefix_len;
    if (info.firmware_url[0] == '/') {
      const char *host_end = source_len > 8 ? strchr(source_url + 8, '/') : nullptr;
      prefix_len = host_end != nullptr ? host_end - source_url : source_len;
    } else {
      const char *dir_end = strrchr(source_url, '/');
      prefix_len = dir_end != nullptr ? dir_end - source_url + 1 : 0;
    }
    info.firmware_url.insert(0, source_url, prefix_len);
  }
#endif
  // This build's version, for comparing with the manifest's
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
}

void HttpRequestUpdate::release_source_url_() {
  if (this->source_url_owned_)
    delete[] this->source_url_;
  this->source_url_owned_ = false;
}

void HttpRequestUpdate::begin_check_(TaskResult *result) {
  result->update = this;
  result->source_url = this->source_url_;
  result->owns_source_url = this->source_url_owned_;
#ifndef USE_UPDATE_CLIENT_CHECK
  result->keep_summary = summary_needed();
#endif
  this->source_url_owned_ = false;
}

void HttpRequestUpdate::end_check_(TaskResult *result) {
  if (this->source_url_ == result->source_url) {
    this->source_url_owned_ = result->owns_source_url;
  } else if (result->owns_source_url) {
    delete[] result->source_url;  // replaced while the check ran
  }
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
#ifdef USE_ESP32
    ESP_LOGW(TAG, "Update check already in progress");
#endif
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
  this->fetch_();
}

void HttpRequestUpdate::stop_initial_check_() {
  this->initial_check_remaining_ = 0;
  this->cancel_interval(INITIAL_CHECK_INTERVAL_ID);
}

void HttpRequestUpdate::fetch_() {
  // Allocated once per check; every path in the task returns via its single defer, which frees it.
  auto *result = new TaskResult();
  this->begin_check_(result);
#ifdef USE_ESP32
  this->task_result_ = result;
  if (xTaskCreate(HttpRequestUpdate::update_task, "update_task", 8192, result, 1, nullptr) != pdPASS) {
    // Ends the check as a failed fetch does, so a pending install resumes the OTA listeners. The task's stack is what
    // could not be allocated.
    result->error_str = LOG_STR("Failed to allocate memory for manifest");
    ESP_LOGE(TAG, "%s: %s", LOG_STR_ARG(result->error_str), result->source_url);
    this->apply_check_(result);
  }
#else
  this->update_task(result);
  this->end_check_(result);
#endif
}

void HttpRequestUpdate::update_task(void *params) {
  auto *result = static_cast<TaskResult *>(params);
  HttpRequestUpdate *this_update = result->update;
  auto *info = &result->info;
  const char *source_url = result->source_url;

  auto container = this_update->request_parent_->get(source_url);

  if (container == nullptr || container->status_code != HTTP_STATUS_OK) {
    if (container != nullptr)
      container->end();
    result->error_str = LOG_STR("Failed to fetch manifest");
    goto defer;  // NOLINT(cppcoreguidelines-avoid-goto)
  }

  {
    RAMAllocator<uint8_t> allocator;
    uint8_t *data = allocator.allocate(container->content_length);
    if (data == nullptr) {
      ESP_LOGE(TAG, "Failed to allocate %zu bytes for manifest", container->content_length);
      container->end();
      result->error_str = LOG_STR("Failed to allocate memory for manifest");
      goto defer;  // NOLINT(cppcoreguidelines-avoid-goto)
    }

    auto read_result = http_read_fully(container.get(), data, container->content_length, MAX_READ_SIZE,
                                       this_update->request_parent_->get_timeout());
    if (read_result.status != HttpReadStatus::OK) {
      if (read_result.status == HttpReadStatus::TIMEOUT) {
        ESP_LOGE(TAG, "Timeout reading manifest");
      } else {
        ESP_LOGE(TAG, "Error reading manifest: %d", read_result.error_code);
      }
      allocator.deallocate(data, container->content_length);
      container->end();
      result->error_str = LOG_STR("Failed to read manifest");
      goto defer;  // NOLINT(cppcoreguidelines-avoid-goto)
    }
    size_t read_index = container->get_bytes_read();
    size_t content_length = container->content_length;

    container->end();
    container.reset();  // Release ownership of the container's shared_ptr

    bool valid = false;
    {  // Scope to ensure JsonDocument is destroyed before deallocating buffer
      // One pointer, so std::function keeps the lambda inline instead of on the heap
      valid = json::parse_json(data, read_index, [result](JsonObject root) -> bool {
        // A missing field fails the parse, which the caller logs
        auto *info = &result->info;
        const char *name = root[ESPHOME_F("name")].as<const char *>();
        const char *version = root[ESPHOME_F("version")].as<const char *>();
        JsonArray builds = root[ESPHOME_F("builds")].as<JsonArray>();
        if (name == nullptr || version == nullptr || builds.isNull())
          return missing_field(result);
        info->title = name;
        info->latest_version = version;

        for (auto build : builds) {
          // A build without a string chipFamily is for another device, as in the client's check
          const char *chip_family = build[ESPHOME_F("chipFamily")].as<const char *>();
          if (chip_family != nullptr && strcmp(chip_family, ESPHOME_VARIANT) == 0) {
            JsonObject ota = build[ESPHOME_F("ota")].as<JsonObject>();
            const char *path = ota[ESPHOME_F("path")].as<const char *>();
            const char *md5 = ota[ESPHOME_F("md5")].as<const char *>();
            if (path == nullptr || path[0] == '\0' || md5 == nullptr || md5[0] == '\0')
              return missing_field(result);
            info->firmware_url = path;
            info->md5 = md5;
            const char *summary = ota[ESPHOME_F("summary")].as<const char *>();
#ifdef USE_UPDATE_CLIENT_CHECK
            // With a checker connected the device downloads only after its check failed, which also cleared that
            // client's copy of the notes, so it keeps them
            if (summary != nullptr) {
#else
            if (result->keep_summary && summary != nullptr) {
#endif
              info->summary = summary;
            }
            if (const char *release_url = ota[ESPHOME_F("release_url")].as<const char *>())
              info->release_url = release_url;
#ifdef USE_OTA_DELTA
            // Null when missing or not an array; named so the loop does not iterate a temporary
            JsonArray deltas = ota[ESPHOME_F("delta")].as<JsonArray>();
            HttpRequestUpdate *self = result->update;
            if (!deltas.isNull() && !self->running_sha256_read_) {
              // Read once per boot; the lock keeps a partition table update from freeing the descriptor
              ota::UpdateLock lock;
              const esp_partition_t *running_part = lock.try_acquire() ? ota::get_running_app_partition() : nullptr;
              esp_err_t err = running_part == nullptr ? ESP_ERR_INVALID_STATE
                                                      : esp_partition_get_sha256(running_part, self->running_sha256_);
              if (err != ESP_OK) {
                ESP_LOGW(TAG, "Delta patches skipped: cannot read the running firmware's hash (%s)",
                         esp_err_to_name(err));
              } else {
                self->running_sha256_read_ = true;
              }
            }
            if (!deltas.isNull() && self->running_sha256_read_) {
              for (JsonObject d : deltas) {
                const char *from_hex = d[ESPHOME_F("from_sha256")].as<const char *>();
                // as<std::string>() would pull in the JSON serializer
                const char *path = d[ESPHOME_F("path")].as<const char *>();
                const char *md5 = d[ESPHOME_F("md5")].as<const char *>();
                uint8_t from[sizeof(self->running_sha256_)];
                if (from_hex == nullptr || path == nullptr || md5 == nullptr || strlen(from_hex) != 2 * sizeof(from) ||
                    !parse_hex(from_hex, from, sizeof(from))) {
                  ESP_LOGW(TAG, "Skipping a malformed delta entry");
                  continue;
                }
                if (memcmp(from, self->running_sha256_, sizeof(from)) == 0) {
                  result->delta_url = path;
                  result->delta_md5 = md5;
                  break;
                }
              }
            }
#endif
            return true;
          }
        }
        result->error_str = LOG_STR("Manifest has no build for this chip");
        return false;
      });
    }
    allocator.deallocate(data, content_length);

    if (!valid) {
      // A missing field, or JSON the parser rejected and logged
      if (result->error_str == nullptr)
        result->error_str = LOG_STR("Failed to parse manifest JSON");
      goto defer;  // NOLINT(cppcoreguidelines-avoid-goto)
    }

#ifdef USE_OTA_DELTA
    merge_url(result->delta_url, source_url);
#endif
    finish_info(*info, source_url);
  }

defer:
  // Release container before vTaskDelete (which doesn't call destructors)
  container.reset();
  if (result->error_str != nullptr) {
    ESP_LOGE(TAG, "%s: %s", LOG_STR_ARG(result->error_str), source_url);  // one line for every failure
  }

  // Defer to the main loop so all update_info_ and state_ writes happen on the
  // same thread as readers (API, MQTT, web server). This is a single defer for
  // both success and error paths to avoid multiple std::function instantiations.
  // Lambda captures only 2 pointers (8 bytes) — fits in std::function SBO on supported toolchains.
  this_update->defer([this_update, result]() { this_update->apply_check_(result); });

  UPDATE_RETURN;
}

void HttpRequestUpdate::apply_check_(TaskResult *result) {
#ifdef USE_ESP32
  const bool old_source = this->source_url_ != result->source_url;
  this->task_result_ = nullptr;
  this->end_check_(result);
  if (old_source) {
    // set_source_url ran during the fetch: its result, and any install waiting on it, is for the old manifest
    delete result;
    this->fetch_();
    return;
  }
#endif
  const Install install = std::exchange(this->install_, Install::INSTALL_NONE);
  // A check that ran while an install started is dropped; that install's own fetch decides
  const bool dropped = install == Install::INSTALL_NONE && this->state_ == update::UPDATE_STATE_INSTALLING;
  const LogString *error = result->error_str;
  if (error == nullptr && !dropped)
    this->update_info_ = std::move(result->info);
#ifdef USE_OTA_DELTA
  std::string delta_url = std::move(result->delta_url);
  std::string delta_md5 = std::move(result->delta_md5);
#endif
  delete result;  // Safe: moved-from state is valid for destruction
  if (error != nullptr)
    this->status_set_error(error);
  if (dropped)
    return;
  if (error == nullptr &&
      (install == Install::INSTALL_FORCED || (install == Install::INSTALL_NEWER && this->update_offered_()))) {
    // Flash from the manifest the device just fetched; if that fails, the entity shows what this manifest offers
    this->install_from_ = this->update_offered_() ? update::UPDATE_STATE_AVAILABLE : update::UPDATE_STATE_NO_UPDATE;
    this->ota_parent_->set_md5(std::move(this->update_info_.md5));
    this->ota_parent_->set_url(this->update_info_.firmware_url);
#ifdef USE_OTA_DELTA
    this->ota_parent_->flash(std::move(delta_url), std::move(delta_md5));
#else
    this->ota_parent_->flash();
#endif
    return;
  }
  // A failed fetch, or nothing newer: the entity shows the error and the state before the install, or its real
  // state, once
  if (error != nullptr) {
    if (install == Install::INSTALL_NONE)
      return;
    this->state_ = this->install_from_;
    this->publish_state();
  } else {
    if (install != Install::INSTALL_NONE) {
      ESP_LOGW(TAG, "Manifest offers no newer version; install skipped");  // explains the OTA_ERROR below
    }
    this->apply_();
  }
  // Then the listeners resume, with OTA_ERROR also when nothing newer was found: the wake word and media player
  // listeners resume only on it. The entity left INSTALLING above, so its own listener changes nothing.
  if (install != Install::INSTALL_NONE)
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
  // Determine new state on main loop (avoids extra lambda captures from task)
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
  if (this->client_check_ == ClientCheck::CLIENT_CHECK_IDLE || result.request_id != this->client_check_request_)
    return;  // already answered, never asked, or for an earlier request
  // The client could not check: the device downloads the manifest, out of the API connection's handler, unless only
  // the notes were asked for and the state is known. An answer would undo an install that started.
  const bool installing = this->state_ == update::UPDATE_STATE_INSTALLING;
  const bool failed = result.latest_version.empty();
  if (failed && !installing && this->client_check_ != ClientCheck::CLIENT_CHECK_NOTES_ONLY) {
    this->client_check_ = ClientCheck::CLIENT_CHECK_FAILED;
    this->client_check_unsent_ = false;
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
  if ((this->state_ != update::UPDATE_STATE_AVAILABLE && !force) || this->install_ != Install::INSTALL_NONE) {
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
  this->install_ = force ? Install::INSTALL_FORCED : Install::INSTALL_NEWER;
#ifdef USE_UPDATE_CLIENT_CHECK
  this->end_client_check_();  // an answer would not be installed
#endif
  if (this->check_running_())
    return;  // the fetch that is running ends the same way
  this->fetch_();
}

}  // namespace esphome::http_request
