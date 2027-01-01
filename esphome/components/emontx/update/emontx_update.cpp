#ifdef USE_ESP32

#include "emontx_update.h"
#include "samba.h"

#include <algorithm>
#include <cinttypes>

#include "freertos/task.h"

#include "esphome/components/network/util.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esp_image_format.h"
#include "esp_ota_ops.h"
#ifdef USE_OTA_PARTITIONS
#include "esphome/components/ota/ota_backend_esp_idf.h"
#endif

namespace esphome::emontx {

ESPHOME_LOG_TAG(TAG, "emontx.update");

constexpr uint32_t INITIAL_CHECK_INTERVAL_ID = 0;
// Connect, TLS, the redirects of a GitHub release download and each stalled read
constexpr uint32_t HTTP_TIMEOUT_MS = 30000;
constexpr size_t MAX_MANIFEST_SIZE = 4096;
// The download shares the processor with the main loop; the SAM-BA exchange then runs ahead of it
constexpr UBaseType_t DOWNLOAD_TASK_PRIORITY = 1;
constexpr UBaseType_t FLASH_TASK_PRIORITY = 5;
// Answers of the main loop to the flash task asking for the UART
constexpr uint32_t UART_GRANTED = 1;
constexpr uint32_t UART_REFUSED = 2;

void EmonTxUpdate::set_emontx(EmonTx *emontx) {
  this->emontx_ = emontx;
  this->update_info_.title = "emonTx firmware";
  // EmonTx decides in its own setup() whether to ask for the version, so register before any setup() runs
  emontx->add_on_version_callback([this](StringRef version) {
    this->update_info_.current_version.assign(version.data(), version.size());
    // Until a manifest has been read, show the installed version as the latest one: Home Assistant
    // reports an update as available when the latest version is empty
    if (this->update_info_.firmware_url.empty()) {
      this->update_info_.latest_version = this->update_info_.current_version;
    }
    if (this->state_ == update::UPDATE_STATE_INSTALLING) {
      return;
    }
    this->publish_offer_state_();
  });
}

void EmonTxUpdate::setup() {
  this->flash_events_ = xQueueCreateStatic(FLASH_EVENT_QUEUE_LENGTH, sizeof(FlashEvent),
                                           this->flash_events_storage_.data(), &this->flash_events_struct_);

  // Check every 10 s until the network is up, at most 6 times; not with `update_interval: never`
  if (this->get_update_interval() != SCHEDULER_DONT_RUN && this->get_update_interval() > 60000) {
    this->initial_check_remaining_ = 6;
    // The retry makes the boot check; the first poll, staggered by its own random offset, could otherwise land
    // right after it and fetch the same manifest again
    this->arm_poller_(App.get_loop_component_start_time() + poll_deadline_interval(this->get_update_interval()));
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
}

void EmonTxUpdate::dump_config() {
  // Before a manifest has been read, latest_version only mirrors the installed version
  const char *latest =
      this->update_info_.firmware_url.empty() ? "(no manifest read yet)" : this->update_info_.latest_version.c_str();
  ESP_LOGCONFIG(TAG,
                "emonTx Update:\n"
                "  Current Version: %s\n"
                "  Latest Version: %s\n"
                "  Source URL: %s\n"
                "  Bootloader Timeout: %" PRIu32 " ms",
                this->update_info_.current_version.c_str(), latest, this->source_url_, this->bootloader_timeout_);
  ESP_LOGCONFIG(TAG, "  IMPORTANT: OTA flash requires the UART SAM-BA bootloader on the emonTx.\n"
                     "  If this is the first OTA flash, install it once via USB:\n"
                     "  copy change-bootloader-uart.uf2 from the emon32-fw release onto the EMONBOOT drive.");
}

// Handles the events posted by the flash task, on the main loop where publishing is safe
void EmonTxUpdate::loop() {
  FlashEvent event;
  while (xQueueReceive(this->flash_events_, &event, 0) == pdTRUE) {
    if (event.kind == FlashEvent::KIND_CLAIM_UART) {
      // The hub only uses the UART from the main loop, so nothing of it is under way here. The claim
      // fails when the hub is paused, and emontx.resume can't end it.
      xTaskNotify(this->flash_task_, this->emontx_->try_claim_uart() ? UART_GRANTED : UART_REFUSED,
                  eSetValueWithOverwrite);
      continue;
    }
    this->update_info_.progress = event.progress;
    if (event.kind == FlashEvent::KIND_PROGRESS) {
      this->publish_state();
      continue;
    }
    this->release_update_lock_();
    if (event.kind == FlashEvent::KIND_ABORTED) {
      this->status_set_error(event.error);
      this->end_flash_(this->state_before_flash_);
      continue;
    }
    this->emontx_->release_uart();
    if (event.kind == FlashEvent::KIND_SUCCEEDED) {
      this->status_clear_error();
      this->end_flash_(update::UPDATE_STATE_NO_UPDATE);
    } else {
      this->status_set_error(LOG_STR("Firmware flash failed"));
      // After an erase the emonTx may no longer have a working application; its version comes back when it
      // answers again
      if (event.kind == FlashEvent::KIND_FAILED) {
        this->update_info_.current_version.clear();
        if (this->update_info_.firmware_url.empty()) {
          this->update_info_.latest_version.clear();  // it only mirrored the installed version
        }
      }
      this->end_flash_(this->state_before_flash_);
    }
  }
  this->disable_loop();
}

// Home Assistant also offers the install while the installed version is unknown
void EmonTxUpdate::perform(bool force) {
  const update::UpdateInfo &info = this->update_info_;
  if (info.firmware_url.empty() ||
      (!force && !info.current_version.empty() &&
       offer_state(info.latest_version, info.current_version) != update::UPDATE_STATE_AVAILABLE)) {
    ESP_LOGW(TAG, "Update not available");
    return;
  }
  this->start_flash(info.firmware_url, this->offer_sha256_.data());
}

bool EmonTxUpdate::start_flash_hex(const std::string &url, const std::string &sha256_hex) {
  std::array<uint8_t, 32> expected;
  if (!parse_sha256(sha256_hex.data(), sha256_hex.size(), expected)) {
    ESP_LOGE(TAG, "The sha256 must be 64 hexadecimal characters, flashing nothing");
    return false;
  }
  return this->start_flash(url, expected.data());
}

bool EmonTxUpdate::start_flash(const std::string &url, const uint8_t *expected_sha256) {
  if (this->flash_events_ == nullptr) {
    // An on_boot automation runs before this component is set up
    ESP_LOGW(TAG, "Not set up yet - ignoring flash request");
    return false;
  }
  if (this->state_ == update::UPDATE_STATE_INSTALLING) {
    ESP_LOGW(TAG, "Flash already in progress - ignoring new request");
    return false;
  }
  if (this->emontx_->is_paused()) {
    ESP_LOGW(TAG, "emonTx is paused by another component - ignoring flash request");
    return false;
  }

  if (!this->acquire_update_lock_()) {
    ESP_LOGW(TAG, "Another update is writing the flash - ignoring flash request");
    return false;
  }

  this->state_before_flash_ = this->state_;
  this->state_ = update::UPDATE_STATE_INSTALLING;
  // Logged only now: a logger.on_message automation could start another flash from here
  ESP_LOGI(TAG, "Flash request received for URL: %s", url.c_str());
  this->update_info_.has_progress = true;
  this->update_info_.progress = 0.0f;
  this->publish_state();

  this->flash_url_ = url;
  this->flash_has_sha256_ = expected_sha256 != nullptr;
  if (expected_sha256 != nullptr) {
    std::copy_n(expected_sha256, this->flash_sha256_.size(), this->flash_sha256_.begin());
  }

  // The download and the flash take about 70 s; a task keeps the main loop and the API running meanwhile
  if (xTaskCreate(flash_task_fn, "emontx_flash", 8192, this, DOWNLOAD_TASK_PRIORITY, &this->flash_task_) != pdPASS) {
    ESP_LOGE(TAG, "Failed to create flash task - aborting");
    this->release_update_lock_();
    this->status_set_error(LOG_STR("Failed to start flash task"));
    this->end_flash_(this->state_before_flash_);
    return false;
  }
  return true;
}

void EmonTxUpdate::end_flash_(update::UpdateState state) {
  this->state_ = state;
  this->update_info_.has_progress = false;
  this->publish_state();
}

void EmonTxUpdate::flash_task_fn(void *param) {
  auto *self = static_cast<EmonTxUpdate *>(param);

  // Last point where giving up leaves the emonTx untouched
  const LogString *error = self->prepare_firmware_();
  // Take the UART as the last step: until here the emonTx parser keeps reading, from here it must not
  // eat the SAM-BA replies. The main loop grants it, see loop().
  if (error == nullptr) {
    self->post_flash_event_(FlashEvent::KIND_CLAIM_UART, 0);
    if (ulTaskNotifyTake(pdTRUE, portMAX_DELAY) != UART_GRANTED) {
      ESP_LOGE(TAG, "emonTx was paused by another component during the download - aborting");
      error = LOG_STR("emonTx is paused");
    }
  }
  if (error != nullptr) {
    self->post_flash_event_(FlashEvent::KIND_ABORTED, 0, error);
    vTaskDelete(nullptr);
    return;
  }
  self->post_flash_event_(FlashEvent::KIND_PROGRESS, 15);
  vTaskPrioritySet(nullptr, FLASH_TASK_PRIORITY);

  self->enter_bootloader_();
  const FlashResult result = self->do_flash_();

  if (result == FlashResult::FLASH_RESULT_SUCCEEDED) {
    ESP_LOGI(TAG, "Firmware flash complete - emonTx rebooting into new firmware");
    self->post_flash_event_(FlashEvent::KIND_SUCCEEDED, 100);
  } else {
    ESP_LOGE(TAG, "%s", LOG_STR_ARG(flash_failure_message(result)));
    self->post_flash_event_(result == FlashResult::FLASH_RESULT_FAILED_UNTOUCHED ? FlashEvent::KIND_FAILED_UNTOUCHED
                                                                                 : FlashEvent::KIND_FAILED,
                            0);
  }

  vTaskDelete(nullptr);
}

#ifndef USE_OTA
// Without ESPHome OTA there is no update lock: this keeps two instances from staging at the same time.
// Main loop only.
static bool staging_in_use = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
#endif

bool EmonTxUpdate::acquire_update_lock_() {
#ifdef USE_OTA
  return this->update_lock_.try_acquire();
#else
  if (staging_in_use)
    return false;
  staging_in_use = true;
  return true;
#endif
}

void EmonTxUpdate::release_update_lock_() {
#ifdef USE_OTA
  this->update_lock_.release();
#else
  staging_in_use = false;
#endif
}

void EmonTxUpdate::post_flash_event_(FlashEvent::Kind kind, uint8_t progress, const LogString *error) {
  const FlashEvent event{kind, progress, error};
  // Drop a progress event rather than block when the queue is full; the outcome must reach loop()
  const TickType_t wait = kind == FlashEvent::KIND_PROGRESS ? 0 : portMAX_DELAY;
  if (xQueueSend(this->flash_events_, &event, wait) == pdTRUE)
    this->enable_loop_soon_any_context();
}

const LogString *EmonTxUpdate::prepare_firmware_() {
  if (!this->download_firmware_()) {
    ESP_LOGE(TAG, "Firmware download failed - aborting");
    return LOG_STR("Firmware download failed");
  }
  ESP_LOGI(TAG, "Downloaded %zu bytes", this->staged_size_);

  if (this->flash_has_sha256_ && !this->staged_sha256_matches_()) {
    ESP_LOGE(TAG, "Firmware SHA256 mismatch - aborting before bootloader entry");
    return LOG_STR("SHA256 verification failed");
  }

  if (!this->validate_firmware_()) {
    ESP_LOGE(TAG, "Firmware validation failed - aborting before bootloader entry");
    return LOG_STR("Firmware validation failed");
  }
  return nullptr;
}

// Hashes what was written to the partition, which is what gets flashed. The hasher stays in this function:
// see the note on the SHA256 class.
bool EmonTxUpdate::staged_sha256_matches_() {
  sha256::SHA256 hasher;
  hasher.init();
  uint8_t buf[512];
  for (size_t done = 0; done < this->staged_size_; done += sizeof(buf)) {
    const size_t len = std::min(sizeof(buf), this->staged_size_ - done);
    esp_err_t err = esp_partition_read(this->staging_partition_, this->staging_offset_ + done, buf, len);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Failed to read staged firmware at byte %zu: %s", done, esp_err_to_name(err));
      return false;
    }
    hasher.add(buf, len);
  }
  hasher.calculate();
  return hasher.equals_bytes(this->flash_sha256_.data());
}

bool EmonTxUpdate::download_firmware_() {
  ESP_LOGI(TAG, "Download request for URL: %s", this->flash_url_.c_str());

  auto container = this->http_request_parent_->start(this->flash_url_.c_str(), "GET", "", {}, {}, HTTP_TIMEOUT_MS);
  if (container == nullptr) {
    ESP_LOGE(TAG, "HTTP GET failed");
    return false;
  }
  if (container->status_code != 200) {
    ESP_LOGE(TAG, "HTTP GET returned status %d", container->status_code);
    container->end();
    return false;
  }
  if (container->content_length == 0) {
    ESP_LOGE(TAG, "Content-Length is 0 or missing");
    container->end();
    return false;
  }
  bool ok = this->stage_firmware_(container.get(), container->content_length);
  container->end();
  return ok;
}

bool EmonTxUpdate::stage_firmware_(http_request::HttpContainer *container, size_t total) {
  if (total > FW_MAX_SIZE) {
    ESP_LOGE(TAG, "Firmware too large (%zu bytes, max %zu)", total, FW_MAX_SIZE);
    return false;
  }

  // Stage the image at the end of the spare OTA slot rather than in RAM: a 120 KB contiguous
  // buffer is often unavailable on a fragmented heap. The app image at the start stays for rollback.
#ifdef USE_OTA_PARTITIONS
  // By address: after a partition table update the cached running partition is stale
  const esp_partition_t *running = ota::get_running_app_partition();
  const esp_partition_t *part = running == nullptr ? nullptr : esp_ota_get_next_update_partition(running);
  if (part != nullptr && ota::ranges_overlap(part->address, part->size, running->address, running->size)) {
    part = nullptr;
  }
#else
  const esp_partition_t *part = esp_ota_get_next_update_partition(nullptr);
#endif
  if (part == nullptr) {
    ESP_LOGE(TAG, "No spare OTA partition to stage the firmware");
    return false;
  }
  const size_t sector = part->erase_size;
  size_t image_end = 0;
  esp_image_metadata_t meta = {};
  const esp_partition_pos_t pos = {.offset = part->address, .size = part->size};
  const esp_err_t verify_err = esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &pos, &meta);
  if (verify_err != ESP_OK && verify_err != ESP_ERR_IMAGE_INVALID) {
    // Out of memory or MMU pages says nothing about the slot: staging could erase the tail of a valid rollback image
    ESP_LOGE(TAG, "Could not check the app image in partition '%s': %s", part->label, esp_err_to_name(verify_err));
    return false;
  }
  if (verify_err == ESP_OK) {
    image_end = meta.image_len;
#if defined(USE_OTA_SIGNED_VERIFICATION_MULTI_KEY)
    // The signature sector follows the image, padded to 4 KB, and is not part of image_len
    image_end = (image_end + 0xFFF) / 0x1000 * 0x1000 + sector;
#elif defined(USE_OTA_SIGNED_VERIFICATION)
    // The signature sector follows the image, padded to 64 KB, and is not part of image_len
    image_end = (image_end + 0xFFFF) / 0x10000 * 0x10000 + sector;
#endif
  }
  const size_t offset = total <= part->size ? (part->size - total) / sector * sector : 0;
  if (total > part->size || offset < image_end) {
    ESP_LOGE(TAG, "Not enough room after the app image in partition '%s' (image %zu, slot %" PRIu32 " bytes)",
             part->label, image_end, part->size);
    return false;
  }
  ESP_LOGI(TAG, "Staging firmware in partition '%s' at 0x%zx", part->label, offset);

  for (size_t off = offset; off < offset + total; off += sector) {
    esp_err_t err = esp_partition_erase_range(part, off, sector);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Partition erase failed at 0x%zx: %s", off, esp_err_to_name(err));
      return false;
    }
  }

  // NOTE: HttpContainer::read() has non-BSD socket semantics - see http_request.h
  uint8_t buf[512];
  size_t received = 0;
  uint8_t last_progress = 0;
  uint32_t last_data_time = millis();
  while (received < total) {
    const size_t want = std::min(sizeof(buf), total - received);
    int len = container->read(buf, want);
    auto result =
        http_request::http_read_loop_result(len, last_data_time, HTTP_TIMEOUT_MS, container->is_read_complete());
    if (result == http_request::HttpReadLoopResult::RETRY)
      continue;
    if (result == http_request::HttpReadLoopResult::TIMEOUT) {
      ESP_LOGE(TAG, "HTTP read timeout at byte %zu", received);
      return false;
    }
    if (result == http_request::HttpReadLoopResult::ERROR) {
      ESP_LOGE(TAG, "HTTP read error at byte %zu", received);
      return false;
    }
    if (result != http_request::HttpReadLoopResult::DATA)
      break;  // COMPLETE
    esp_err_t err = esp_partition_write(part, offset + received, buf, len);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Partition write failed at byte %zu: %s", received, esp_err_to_name(err));
      return false;
    }
    received += len;
    // The download is the first 10 % of the install
    const uint8_t progress = static_cast<uint8_t>(received * 10u / total);
    if (progress != last_progress) {
      last_progress = progress;
      this->post_flash_event_(FlashEvent::KIND_PROGRESS, progress);
    }
  }
  if (received != total) {
    ESP_LOGE(TAG, "HTTP read incomplete: %zu / %zu bytes", received, total);
    return false;
  }

  this->staging_partition_ = part;
  this->staging_offset_ = offset;
  this->staged_size_ = total;
  return true;
}

/// One manifest check: handed to the check task and back to the main loop.
struct EmonTxUpdate::CheckResult {
  EmonTxUpdate *self;
  ManifestOffer offer;
  const LogString *error;  // nullptr when `offer` is filled
};

void EmonTxUpdate::check() {
  if (this->state_ == update::UPDATE_STATE_INSTALLING) {
    return;
  }
  if (!network::is_connected()) {
    ESP_LOGD(TAG, "Network not connected, skipping update check");
    return;
  }
  // A check with the network up is the boot check: no need for the retry any more
  this->cancel_interval(INITIAL_CHECK_INTERVAL_ID);
  if (this->check_result_ != nullptr) {
    ESP_LOGW(TAG, "Update check already in progress");
    return;
  }

  // The request takes seconds (TLS, two redirects); a task keeps the main loop running meanwhile
  auto *result = new CheckResult{this, {}, nullptr};
  this->check_result_ = result;
  if (xTaskCreate(check_task_fn, "emontx_check", 8192, result, 1, nullptr) != pdPASS) {
    ESP_LOGE(TAG, "Failed to create the update check task");
    this->status_set_error(LOG_STR("Failed to start update check task"));
    this->check_result_ = nullptr;
    delete result;
  }
}

void EmonTxUpdate::check_task_fn(void *param) {
  auto *result = static_cast<CheckResult *>(param);
  EmonTxUpdate *self = result->self;
  result->error = self->fetch_manifest_(result->offer);
  // update_info_ and state_ are written on the main loop only, where their readers run
  self->defer([self, result]() { self->apply_check_(result); });
  vTaskDelete(nullptr);
}

void EmonTxUpdate::apply_check_(CheckResult *result) {
  this->check_result_ = nullptr;
  if (result->error != nullptr) {
    this->status_set_error(result->error);
  } else if (this->state_ != update::UPDATE_STATE_INSTALLING) {
    ManifestOffer &offer = result->offer;
    if (!offer.title.empty()) {
      this->update_info_.title = std::move(offer.title);
    }
    this->update_info_.latest_version = std::move(offer.version);
    this->update_info_.release_url = std::move(offer.release_url);
    this->update_info_.summary = std::move(offer.summary);
    this->update_info_.firmware_url = std::move(offer.firmware_url);
    this->offer_sha256_ = offer.sha256;
    this->status_clear_error();
    this->publish_offer_state_();
    // Logged only now: a logger.on_message automation could start a flash, whose state the offer would overwrite
    ESP_LOGD(TAG, "Latest version: %s", this->update_info_.latest_version.c_str());
  }
  delete result;
}

void EmonTxUpdate::publish_offer_state_() {
  const bool was_available = this->state_ == update::UPDATE_STATE_AVAILABLE;
  this->state_ = offer_state(this->update_info_.latest_version, this->update_info_.current_version);
  this->update_info_.has_progress = false;
  this->update_info_.progress = 0.0f;
  this->publish_state();
  if (this->state_ == update::UPDATE_STATE_AVAILABLE && !was_available && this->update_available_trigger_) {
    this->update_available_trigger_->trigger(this->update_info_);
  }
}

const LogString *EmonTxUpdate::fetch_manifest_(ManifestOffer &offer) {
  ESP_LOGD(TAG, "Fetching manifest");

  auto container = this->http_request_parent_->start(this->source_url_, "GET", "", {}, {}, HTTP_TIMEOUT_MS);
  if (container == nullptr || container->status_code != 200) {
    if (container != nullptr) {
      container->end();
    }
    ESP_LOGE(TAG, "Failed to fetch manifest from %s", this->source_url_);
    return LOG_STR("Failed to fetch manifest");
  }

  // The manifest is under 1 KB. Read until the response is complete, so a chunked one is read too, and
  // stop at MAX_MANIFEST_SIZE: the server decides how much it sends.
  // NOTE: HttpContainer::read() has non-BSD socket semantics - see http_request.h
  std::string body;
  uint8_t buf[256];
  uint32_t last_data_time = millis();
  auto result = http_request::HttpReadLoopResult::COMPLETE;
  while (body.size() <= MAX_MANIFEST_SIZE) {
    int read_or_error = container->read(buf, sizeof(buf));
    result = http_request::http_read_loop_result(read_or_error, last_data_time, HTTP_TIMEOUT_MS,
                                                 container->is_read_complete());
    if (result == http_request::HttpReadLoopResult::RETRY)
      continue;
    if (result != http_request::HttpReadLoopResult::DATA)
      break;  // COMPLETE, ERROR or TIMEOUT
    body.append(reinterpret_cast<char *>(buf), read_or_error);
  }
  container->end();

  if (result == http_request::HttpReadLoopResult::ERROR || result == http_request::HttpReadLoopResult::TIMEOUT) {
    ESP_LOGE(
        TAG, "Failed to read manifest (%s after %zu bytes)",
        result == http_request::HttpReadLoopResult::TIMEOUT ? LOG_STR_LITERAL("timeout") : LOG_STR_LITERAL("error"),
        body.size());
    return LOG_STR("Failed to read manifest");
  }

  if (body.size() > MAX_MANIFEST_SIZE) {
    ESP_LOGE(TAG, "Manifest larger than %zu bytes", MAX_MANIFEST_SIZE);
    return LOG_STR("Manifest too large");
  }
  if (!parse_manifest(reinterpret_cast<const uint8_t *>(body.data()), body.size(), offer)) {
    ESP_LOGE(TAG, "Failed to parse manifest");
    return LOG_STR("Failed to parse manifest");
  }
  resolve_firmware_url(this->source_url_, offer.firmware_url);
  return nullptr;
}

}  // namespace esphome::emontx

#endif
