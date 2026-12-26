#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include <atomic>
#include <cstdint>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "esphome/components/usb_host/usb_host.h"
#include "scsi_disk.h"

namespace esphome::usb_storage {

/** A USB mass storage device, such as a stick or a card reader.
 *
 * The device is set up in the background after it is plugged in, and a user sees it through has_media() and the media
 * generation. Only the first logical unit is used.
 *
 * A transfer blocks the calling task until the device has answered. The answers arrive on the USB task of the client.
 * Only control requests, which are used to recover from an error, also need the USB host library that the main loop
 * runs, so a wait on the main loop runs it.
 */
class USBStorage final : public ScsiDisk, public usb_host::USBClient {
 public:
  using usb_host::USBClient::USBClient;

  void setup() override;
  void loop() override;
  void dump_config() override;

 protected:
  static constexpr uint32_t PROBE_TIMEOUT_ID = 0;

  void on_connected() override;
  void on_disconnected() override;

  TransferResult transfer_(bool in, uint32_t len, uint32_t timeout_ms) override;
  bool clear_halt_(bool in) override;
  void reset_transport_() override;
  bool is_usable_() const override { return this->usable_.load(); }
  void on_media_lost_() override;
  void set_warning_(bool warning) override;

  bool find_interface_();
  void probe_in_(uint32_t delay_ms);
  /// One step of the set up, on the main loop
  void probe_step_();
  static void transfer_done_cb(usb_transfer_t *transfer);
  bool wait_done_(SemaphoreHandle_t done, uint32_t timeout_ms);
  /// False while an earlier control request has not been answered. The host library cannot cancel one.
  bool control_ready_();
  bool control_request_(uint8_t type, uint8_t request, uint16_t index);
  void cancel_transfers_();

  usb_transfer_t *bulk_transfer_{nullptr};
  usb_transfer_t *control_transfer_{nullptr};
  SemaphoreHandle_t bulk_done_{nullptr};
  SemaphoreHandle_t control_done_{nullptr};
  uint32_t max_bulk_size_{0};
  uint16_t packet_size_{0};
  uint8_t in_endpoint_{0};
  uint8_t out_endpoint_{0};
  uint8_t interface_{0};
  bool claimed_{false};
  bool control_pending_{false};
  /// A recovery was cut short, so the device can be in the middle of a command
  bool reset_needed_{false};
  std::atomic<bool> usable_{false};
  // Set by transfers, which can run on another task; loop() handles them
  std::atomic<bool> media_lost_{false};
  std::atomic<bool> warning_{false};
  std::atomic<bool> warning_changed_{false};
};

}  // namespace esphome::usb_storage

#endif
