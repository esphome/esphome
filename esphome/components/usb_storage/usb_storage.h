#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include <atomic>
#include <cstdint>
#include <span>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "esphome/components/storage/block_device.h"
#include "esphome/components/usb_host/usb_host.h"

namespace esphome::usb_storage {

enum class TransferResult : uint8_t {
  TRANSFER_RESULT_OK,
  TRANSFER_RESULT_STALL,
  TRANSFER_RESULT_FAILED,  // Also a timeout, and a device that is gone
};

enum class CommandResult : uint8_t {
  COMMAND_RESULT_OK,
  COMMAND_RESULT_CHECK,   // The device refused the command; REQUEST SENSE tells why
  COMMAND_RESULT_FAILED,  // The transport failed, and was reset
};

/// Why a device refused a command
struct Sense {
  uint8_t key;
  uint8_t code;  // Additional sense code
};

/** A USB mass storage device (SCSI commands over the bulk-only transport), such as a stick or a card reader.
 *
 * The device is set up in the background after it is plugged in, and a user sees it through has_media() and the media
 * generation. Only the first logical unit is used.
 *
 * A transfer blocks the calling task until the device has answered. The answers arrive on the USB task of the client.
 * Only control requests, which are used to recover from an error, also need the USB host library that the main loop
 * runs, so a wait on the main loop runs it.
 */
class USBStorage final : public storage::BlockDevice, public usb_host::USBClient {
 public:
  using usb_host::USBClient::USBClient;

  void setup() override;
  void loop() override;
  void dump_config() override;

 protected:
  static constexpr uint32_t PROBE_TIMEOUT_ID = 0;

  void on_connected() override;
  void on_disconnected() override;

  storage::StorageError device_read(uint32_t block, uint32_t offset, void *buf, uint32_t len) override;
  storage::StorageError device_program(uint32_t block, uint32_t offset, const void *buf, uint32_t len) override;
  storage::StorageError device_sync() override;

  bool find_interface_();
  void probe_in_(uint32_t delay_ms);
  /// One attempt to get the device ready, on the main loop
  void probe_();
  bool read_geometry_();
  void drop_media_();

  static void transfer_done_cb(usb_transfer_t *transfer);
  bool wait_done_(SemaphoreHandle_t done, uint32_t timeout_ms);
  /// Run bulk_transfer_ on an endpoint
  TransferResult transfer_(uint8_t endpoint, uint32_t len, uint32_t timeout_ms);
  bool control_request_(uint8_t type, uint8_t request, uint16_t index);
  void cancel_transfers_();
  bool clear_halt_(uint8_t endpoint);
  void reset_transport_();

  /// Run a command with a data phase into in or from out; one of them is nullptr. received is the length that came in.
  CommandResult command_(std::span<const uint8_t> command, uint8_t *in, const uint8_t *out, uint32_t len,
                         uint32_t timeout_ms, uint32_t *received = nullptr);
  CommandResult read_status_(uint32_t timeout_ms, uint32_t expected);
  bool request_sense_(Sense &sense, uint32_t timeout_ms);
  storage::StorageError transfer_blocks_(uint32_t block, uint8_t *in, const uint8_t *out, uint32_t count);

  usb_transfer_t *bulk_transfer_{nullptr};
  usb_transfer_t *control_transfer_{nullptr};
  SemaphoreHandle_t bulk_done_{nullptr};
  SemaphoreHandle_t control_done_{nullptr};
  uint32_t tag_{0};
  uint32_t max_bulk_{0};  // Bytes per bulk transfer
  uint16_t in_packet_size_{0};
  uint8_t in_endpoint_{0};
  uint8_t out_endpoint_{0};
  uint8_t interface_{0};
  uint8_t probe_failures_{0};
  bool claimed_{false};
  bool sync_unsupported_{false};
  /// A control request got no answer. The host library cannot cancel one, so the device is left alone until it is gone
  bool control_stuck_{false};
  std::atomic<bool> usable_{false};
  /// Media was lost during a transfer, possibly on another task; loop() looks for it again
  std::atomic<bool> media_lost_{false};
};

}  // namespace esphome::usb_storage

#endif
