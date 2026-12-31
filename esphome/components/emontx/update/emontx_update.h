#pragma once

#ifdef USE_ESP32

#include <array>
#include <string>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "esphome/core/component.h"
#include "esphome/components/http_request/http_request.h"
#include "esphome/components/sha256/sha256.h"
#include "esphome/components/update/update_entity.h"
#ifdef USE_OTA
#include "esphome/components/ota/ota_backend.h"
#endif
#include "../emontx.h"
#include "flash_result.h"
#include "manifest.h"
#include "esp_partition.h"

namespace esphome::emontx {

/// Posted by the flash task, handled in loop(). Copied by value through the queue.
struct FlashEvent {
  /// KIND_ABORTED: given up before bootloader entry. KIND_FAILED_UNTOUCHED: given up after it, before the first
  /// erase. KIND_FAILED: given up after the first erase.
  enum Kind : uint8_t {
    KIND_PROGRESS,
    KIND_CLAIM_UART,
    KIND_SUCCEEDED,
    KIND_ABORTED,
    KIND_FAILED_UNTOUCHED,
    KIND_FAILED,
  } kind;
  uint8_t progress;
  const LogString *error;  // why, for KIND_ABORTED
};

static constexpr size_t FLASH_EVENT_QUEUE_LENGTH = 32;

/**
 * Offers the emonTx firmware release named by a manifest, and flashes it into the ATSAMD21J17 of the
 * emonTx over UART, with the SAM-BA bootloader protocol (as BOSSA does).
 *
 * A FreeRTOS task downloads the image into the spare OTA partition and validates it, puts the emonTx
 * into its bootloader ('e' then 'y'), and for each row erases it and writes its pages (PBC, 16 word
 * writes with MANW=1, WP), then resets the SAMD21. The manifest is read on a task of its own. Both
 * report to the main loop, which alone changes and publishes the state.
 *
 * References: BOSSA Samba.cpp, D2xNvmFlash.cpp (ShumaTech); SAMD21 datasheet section 22.
 */
class EmonTxUpdate final : public update::UpdateEntity, public PollingComponent {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  void update() override { this->check(); }  // PollingComponent - delegates to check()
  void perform(bool force) override;
  void check() override;

  /// Starts the task that downloads, checks, validates and flashes the image. False when refused.
  /// expected_sha256 is nullptr when none is expected.
  bool start_flash(const std::string &url, const uint8_t *expected_sha256);
  /// As start_flash() with the expected checksum as 64 hexadecimal characters. Flashes nothing when it is not.
  bool start_flash_hex(const std::string &url, const std::string &sha256_hex);

  void set_emontx(EmonTx *emontx);
  void set_http_request_parent(http_request::HttpRequestComponent *parent) { this->http_request_parent_ = parent; }
  void set_source_url(const char *url) { this->source_url_ = url; }
  void set_bootloader_timeout(uint32_t ms) { this->bootloader_timeout_ = ms; }

 protected:
  struct CheckResult;
  static void check_task_fn(void *param);
  /// Reads and parses the manifest. Returns why it failed, or nullptr with `offer` filled.
  const LogString *fetch_manifest_(ManifestOffer &offer);
  void apply_check_(CheckResult *result);
  void publish_offer_state_();

  /// Leaves the INSTALLING state for `state` and publishes it. The caller releases the lock and the pause.
  void end_flash_(update::UpdateState state);
  /// One flash at a time uses the spare partition, among the instances of this platform and with ESPHome OTA.
  bool acquire_update_lock_();
  void release_update_lock_();
  static void flash_task_fn(void *param);

  /// Downloads, checks and validates the image. Returns why it failed, or nullptr when it is ready to flash.
  const LogString *prepare_firmware_();
  bool download_firmware_();
  /// True when the staged image has the SHA256 start_flash() was given.
  bool staged_sha256_matches_();
  /// Streams the body of an open HTTP response into the spare OTA partition.
  bool stage_firmware_(http_request::HttpContainer *container, size_t total);
  /// Checks the size and the ARM vector table of the staged image, without touching the SAMD21.
  bool validate_firmware_();
  void enter_bootloader_();
  FlashResult do_flash_();
  /// Resets the SAMD21 out of its bootloader. False when the bootloader still answers.
  bool reset_samd21_();

  /// Auto-baud, binary mode and version query. Fills ver_out with the version string.
  bool samba_init_(char *ver_out, size_t ver_size);
  bool samba_version_(char *ver_out, size_t ver_size);
  /// SAM-BA 'W': write a 32-bit word. There is no reply over UART.
  void samba_write_word_(uint32_t addr, uint32_t value);
  /// SAM-BA 'w': read a 32-bit word.
  bool samba_read_word_(uint32_t addr, uint32_t &value_out);

  /// SAM-BA 'Z': CRC16 (XMODEM) the bootloader computes over `len` bytes of its memory.
  bool samba_checksum_(uint32_t addr, uint32_t len, uint16_t &crc_out);
  /// Reads `len` bytes of the staged image at `offset`; what lies past its end reads as 0xFF, as flashed.
  bool read_staged_(size_t offset, uint8_t *buf, size_t len);
  /// Compares `page_count` pages of the SAMD21 flash, from `first_page`, with the staged image.
  bool verify_pages_(uint32_t first_page, uint32_t page_count);

  bool nvm_wait_ready_(uint32_t timeout_ms = 3000);
  bool nvm_command_(uint8_t cmd);
  bool nvm_erase_row_(uint32_t row_byte_addr);
  /// Writes SAMD21_PAGE_SIZE bytes to the page with absolute index page_idx.
  bool nvm_write_page_(uint32_t page_idx, const uint8_t *data);

  void uart_flush_rx_();
  void uart_write_(const char *data, size_t len);
  bool uart_read_bytes_(uint8_t *buf, size_t len, uint32_t timeout_ms);

  /// Safe from any task: queues the event and wakes loop() to handle it.
  void post_flash_event_(FlashEvent::Kind kind, uint8_t progress, const LogString *error = nullptr);

  EmonTx *emontx_{nullptr};
  http_request::HttpRequestComponent *http_request_parent_{nullptr};
  const char *source_url_{nullptr};  // literal from codegen
  uint32_t bootloader_timeout_{0};
  uint8_t initial_check_remaining_{0};
  bool flash_has_sha256_{false};
  update::UpdateState state_before_flash_{update::UPDATE_STATE_UNKNOWN};
  /// Checksum of the offered image; update_info_ holds the rest of the offer.
  std::array<uint8_t, 32> offer_sha256_{};
  /// What the flash task downloads and expects, fixed by start_flash() before the task starts.
  std::string flash_url_;
  std::array<uint8_t, 32> flash_sha256_{};

  QueueHandle_t flash_events_{nullptr};
  TaskHandle_t flash_task_{nullptr};
  CheckResult *check_result_{nullptr};  // set while a manifest check runs on its task
  StaticQueue_t flash_events_struct_{};
  std::array<uint8_t, FLASH_EVENT_QUEUE_LENGTH * sizeof(FlashEvent)> flash_events_storage_{};
  /// Spare OTA partition holding the downloaded image at staging_offset_.
  const esp_partition_t *staging_partition_{nullptr};
  size_t staging_offset_{0};
  size_t staged_size_{0};
#ifdef USE_OTA
  /// Held from download until the flash ends, so an ESPHome OTA can't overwrite the staged image.
  ota::UpdateLock update_lock_;
#endif
};

template<typename... Ts> class FlashFirmwareAction final : public Action<Ts...>, public Parented<EmonTxUpdate> {
 public:
  TEMPLATABLE_VALUE(std::string, url)
  TEMPLATABLE_VALUE(std::string, sha256)

  void play(const Ts &...x) override {
    const std::string url = this->url_.value(x...);
    if (this->sha256_.has_value()) {
      this->parent_->start_flash_hex(url, this->sha256_.value(x...));
    } else {
      this->parent_->start_flash(url, nullptr);
    }
  }
};

}  // namespace esphome::emontx

#endif
