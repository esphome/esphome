#pragma once

#include <cstdint>
#include <span>

#include "esphome/components/storage/block_device.h"

namespace esphome::usb_host {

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
  uint8_t code;   // Additional sense code
  bool deferred;  // The error belongs to an earlier command
};

/** A disk that takes SCSI commands over the USB bulk-only transport.
 *
 * This is the part that does not depend on the USB host; a subclass moves the data. Everything runs with mutex() held.
 */
class ScsiDisk : public storage::BlockDevice {
 public:
  ScsiDisk() { this->geometry_.flags = storage::BLOCK_FLAG_REMOVABLE; }

 protected:
  /// Move len bytes between buffer_ and the device, and set transferred_.
  virtual TransferResult transfer(bool in, uint32_t len, uint32_t timeout_ms) = 0;
  virtual bool clear_halt(bool in) = 0;
  /// Bring the device back to the point where it waits for a command.
  virtual void reset_transport() = 0;
  /// False once the device is gone. Another task can change it at any time.
  virtual bool is_usable() const = 0;
  /// The media went away, or the device stopped answering, during a transfer, so the subclass has to start calling
  /// probe_() again.
  virtual void on_media_lost() = 0;
  virtual void set_warning(bool warning) = 0;

  storage::StorageError device_read(uint32_t block, uint32_t offset, void *buf, uint32_t len) override;
  storage::StorageError device_program(uint32_t block, uint32_t offset, const void *buf, uint32_t len) override;
  storage::StorageError device_sync() override;

  /// Start with a new device that has whole packets of in_packet_size and takes max_bulk bytes per transfer.
  void start_device_(uint16_t in_packet_size, uint32_t max_bulk);
  /// The result of probe_() for a device that is no disk
  static constexpr uint32_t PROBE_NOT_A_DISK = UINT32_MAX;

  /// One attempt to get the device ready. Returns the time until the next one, 0 when it is ready, or
  /// PROBE_NOT_A_DISK.
  uint32_t probe_();
  void drop_media_();

  /// Reports whether the command worked; has_media() tells whether the media can be used.
  CommandResult read_geometry_(bool read_only);
  bool is_write_protected_();
  /// drop_media_() during a transfer
  void lose_media_();
  /// Run a command with a data phase into in or from out; one of them is nullptr. received is the length of the data
  /// that the device says is good.
  CommandResult command_(std::span<const uint8_t> command, uint8_t *in, const uint8_t *out, uint32_t len,
                         uint32_t timeout_ms, uint32_t &received);
  CommandResult read_status_(uint32_t timeout_ms, uint32_t &residue);
  bool request_sense_(Sense &sense, uint32_t timeout_ms);
  /// Run a command of a user, with retries, and turn a refusal into an error.
  storage::StorageError run_(std::span<const uint8_t> command, uint8_t *in, const uint8_t *out, uint32_t len,
                             uint8_t attempts);
  storage::StorageError transfer_blocks_(uint32_t block, uint8_t *in, const uint8_t *out, uint32_t len);

  uint8_t *buffer_{nullptr};
  uint32_t transferred_{0};
  uint32_t tag_{0};
  uint32_t max_bulk_{0};
  uint16_t in_packet_size_{0};
  uint8_t probe_failures_{0};
  bool size_warned_{false};
  bool sync_unsupported_{false};
  bool ignore_residue_{false};
  /// Not asked again until the device is ready, so that it cannot keep it from getting ready
  bool mode_sense_failed_{false};
  bool unsynced_{false};
  /// The device was reset while it could still hold data in its cache; the next sync reports it
  bool writes_lost_{false};
};

}  // namespace esphome::usb_host
