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
#include "manifest.h"
#include "esp_partition.h"

namespace esphome::emontx {

/// Posted by the flash task, handled in loop(). Copied by value through the queue.
struct FlashEvent {
  enum Kind : uint8_t { KIND_PROGRESS, KIND_SUCCEEDED, KIND_FAILED } kind;
  uint8_t progress;
};

static constexpr size_t FLASH_EVENT_QUEUE_LENGTH = 32;

/**
 * Offers the emonTx firmware release named by a manifest, and flashes it into the ATSAMD21J17 of the
 * emonTx over UART, with the SAM-BA bootloader protocol (as BOSSA does).
 *
 * The image is downloaded into the spare OTA partition and validated. A FreeRTOS task then puts the
 * emonTx into its bootloader ('e' then 'y'), and for each row erases it and writes its pages (PBC,
 * 16 word writes with MANW=1, WP), then resets the SAMD21.
 *
 * References: BOSSA Samba.cpp, D2xNvmFlash.cpp (ShumaTech); SAMD21 datasheet §22.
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

  /// Downloads, checks and validates the image, then starts the flash task. False when refused or when
  /// the download, the checksum or the validation fails. expected_sha256 is nullptr when none is expected.
  bool start_flash(const std::string &url, const uint8_t *expected_sha256);
  /// As start_flash() with the expected checksum as 64 hexadecimal characters. Flashes nothing when it is not.
  bool start_flash_hex(const std::string &url, const std::string &sha256_hex);

  void set_emontx(EmonTx *emontx);
  void set_http_request_parent(http_request::HttpRequestComponent *parent) { this->http_request_parent_ = parent; }
  void set_source_url(const char *url) { this->source_url_ = url; }
  void set_bootloader_timeout(uint32_t ms) { this->bootloader_timeout_ = ms; }

 protected:
  bool fetch_manifest_();
  void publish_offer_state_();

  /// Leaves the INSTALLING state for `state` and publishes it. The caller releases the lock and the pause.
  void end_flash_(update::UpdateState state);
  void release_update_lock_();
  static void flash_task_fn(void *param);

  bool download_firmware_(const std::string &url, sha256::SHA256 &hasher);
  /// Streams the body of an open HTTP response into the spare OTA partition.
  bool stage_firmware_(http_request::HttpContainer *container, size_t total, sha256::SHA256 &hasher);
  /// Checks the size and the ARM vector table of the staged image, without touching the SAMD21.
  bool validate_firmware_();
  void enter_bootloader_();
  bool do_flash_();

  /// Auto-baud, binary mode and version query. Fills ver_out with the version string.
  bool samba_init_(char *ver_out, size_t ver_size);
  bool samba_version_(char *ver_out, size_t ver_size);
  /// SAM-BA 'W': write a 32-bit word. There is no reply over UART.
  void samba_write_word_(uint32_t addr, uint32_t value);
  /// SAM-BA 'w': read a 32-bit word.
  bool samba_read_word_(uint32_t addr, uint32_t &value_out);

  bool nvm_wait_ready_(uint32_t timeout_ms = 3000);
  bool nvm_command_(uint8_t cmd);
  bool nvm_erase_row_(uint32_t row_byte_addr);
  /// Writes SAMD21_PAGE_SIZE bytes to the page with absolute index page_idx.
  bool nvm_write_page_(uint32_t page_idx, const uint8_t *data);

  void uart_flush_rx_();
  void uart_write_(const char *data, size_t len);
  bool uart_read_bytes_(uint8_t *buf, size_t len, uint32_t timeout_ms);

  /// Safe from any task: queues the event and wakes loop() to handle it.
  void post_flash_event_(FlashEvent::Kind kind, uint8_t progress);

  EmonTx *emontx_{nullptr};
  http_request::HttpRequestComponent *http_request_parent_{nullptr};
  const char *source_url_{nullptr};  // literal from codegen
  uint32_t bootloader_timeout_{0};
  uint8_t initial_check_remaining_{0};
  /// From start_flash() until loop() handles the outcome. Only the main loop reads or writes it.
  bool flashing_{false};
  bool has_offer_{false};
  update::UpdateState state_before_flash_{update::UPDATE_STATE_UNKNOWN};
  ManifestOffer offer_;

  QueueHandle_t flash_events_{nullptr};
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
