#pragma once

#include <cstdint>
#include <vector>

#include "esphome/components/usb_host/storage/scsi_disk.h"

namespace esphome::usb_host::testing {

enum class Fault : uint8_t {
  FAULT_NONE,
  FAULT_STALL_COMMAND,
  FAULT_STALL_DATA,
  FAULT_STALL_STATUS,
  FAULT_NO_ANSWER,
  FAULT_BUS_ERROR,
  FAULT_BAD_SIGNATURE,
  FAULT_OLD_TAG,
  FAULT_SHORT_DATA,
  FAULT_EMPTY_PACKET,  // An empty packet between the data and the status
  FAULT_PADDED_DATA,   // Data of the full length, but the residue says that the end of it is not good
  FAULT_MEDIUM_ERROR,  // Refused before the data
  FAULT_WRITE_FAILED,  // All data taken, but the status says that it was not stored
  FAULT_WRITE_PROTECT,
  FAULT_COUNT,
};

/** A driver under test on top of a model of a USB stick.
 *
 * The model follows the bulk-only transport step by step. It fails the test when the driver breaks the order, uses a
 * halted endpoint or sends a command that does not fit the media.
 */
class FakeStick : public ScsiDisk {
 public:
  explicit FakeStick(uint16_t packet_size = 512, uint32_t block_size = 512, uint32_t block_count = 1024);

  using ScsiDisk::PROBE_NOT_A_DISK;

  void plug_in();
  void unplug();
  void swap_media();
  /// Let the driver set the device up, for at most this many steps. Returns the result of the last step.
  uint32_t run_probe(int steps = 40);

  const uint8_t *block(uint32_t number) const { return &this->disk[number * this->block_size]; }

  std::vector<uint8_t> disk;
  uint32_t block_size;
  uint32_t block_count;
  uint32_t last_block_offset{0};   // Added to the reported last block
  Fault fault{Fault::FAULT_NONE};  // Happens once, in the next command that moves blocks
  bool broken{false};              // Every read and write fails with a medium error
  bool silent{false};              // Never answers
  bool silent_capacity{false};     // Does not send its capacity
  bool present{false};
  bool has_card{true};
  bool attention{false};  // The next command is refused with "media changed"
  bool was_reset{false};  // The next command is refused with "reset occurred"
  bool write_protected{false};
  bool has_mode_sense{true};
  bool swap_at_mode_sense{false};  // Refuses the first request for its mode pages with "media changed"
  bool silent_mode_sense{false};   // Does not answer a request for its mode pages
  bool has_sync{true};
  uint8_t sync_error{0};       // The code that refuses a sync
  uint8_t sense_length{18};    // How much of the sense data the device sends
  bool deferred_error{false};  // The next command is refused for a write that seemed fine
  bool bogus_residue{false};   // Always reports missing data
  bool padded_inquiry{false};  // Reports missing data in its INQUIRY reply
  uint8_t type{0};
  int not_ready{0};  // This many commands are refused while the device starts up
  int syncs{0};
  int mode_senses{0};
  int resets{0};
  int media_lost{0};
  bool warning{false};

 protected:
  enum class Phase : uint8_t { PHASE_COMMAND, PHASE_DATA, PHASE_STATUS };

  TransferResult transfer(bool in, uint32_t len, uint32_t timeout_ms) override;
  bool clear_halt(bool in) override;
  void reset_transport() override;
  bool is_usable() const override { return this->present; }
  void on_media_lost() override { this->media_lost++; }
  void set_warning(bool warning) override { this->warning = warning; }

  void start_command_();
  void refuse_(uint8_t key, uint8_t code, bool deferred = false);
  TransferResult stall_(bool in);
  TransferResult move_data_(bool in, uint32_t len);
  TransferResult send_status_();
  /// Whether the pending fault is this one; it is used up then
  bool take_(Fault fault);

  std::vector<uint8_t> transfer_buffer_;
  std::vector<uint8_t> data_;
  uint8_t command_block_[16]{};
  uint32_t tag_{0};
  uint32_t length_{0};
  uint32_t position_{0};
  uint32_t residue_{0};
  uint16_t packet_size_;
  Phase phase_{Phase::PHASE_COMMAND};
  uint8_t status_{0};
  uint8_t key_{0};
  uint8_t code_{0};
  bool deferred_{false};
  bool data_in_{false};
  bool halted_[2]{};
};

}  // namespace esphome::usb_host::testing
