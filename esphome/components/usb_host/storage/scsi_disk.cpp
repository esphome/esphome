#include "scsi_disk.h"

#include <algorithm>
#include <cinttypes>
#include <cstring>
#include <utility>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::usb_host {

ESPHOME_LOG_TAG(STORAGE_TAG, "usb_host.storage");

using storage::StorageError;

static constexpr uint32_t MAX_BLOCKS = 128;  // Some devices fail on longer commands
static constexpr uint8_t MAX_ATTEMPTS = 3;
// For all attempts of a command together
static constexpr uint32_t COMMAND_TIMEOUT_MS = 5000;
// Commands of the set up run on the main loop, and are repeated when the device needs more time
static constexpr uint32_t PROBE_TIMEOUT_MS = 500;
static constexpr uint32_t NOT_READY_INTERVAL_MS = 250;
static constexpr uint32_t NO_MEDIA_INTERVAL_MS = 1000;
static constexpr uint32_t NO_ANSWER_INTERVAL_MS = 3000;
static constexpr uint32_t GIVEN_UP_INTERVAL_MS = 10000;
static constexpr uint8_t MAX_PROBE_FAILURES = 20;

// Bulk-only transport
static constexpr uint32_t COMMAND_SIGNATURE = 0x43425355;
static constexpr uint32_t STATUS_SIGNATURE = 0x53425355;
static constexpr uint8_t FLAG_IN = 0x80;
static constexpr uint8_t STATUS_FAILED = 1;
static constexpr size_t MAX_COMMAND = 16;

struct CommandBlock {
  uint32_t signature;
  uint32_t tag;
  uint32_t data_length;
  uint8_t flags;
  uint8_t lun;
  uint8_t command_length;
  uint8_t command[MAX_COMMAND];
} PACKED;
static_assert(sizeof(CommandBlock) == 31);

struct CommandStatus {
  uint32_t signature;
  uint32_t tag;
  uint32_t residue;
  uint8_t status;
} PACKED;
static_assert(sizeof(CommandStatus) == 13);

// SCSI
static constexpr uint8_t CMD_TEST_UNIT_READY = 0x00;
static constexpr uint8_t CMD_REQUEST_SENSE = 0x03;
static constexpr uint8_t CMD_INQUIRY = 0x12;
static constexpr uint8_t CMD_MODE_SENSE = 0x1A;
static constexpr uint8_t CMD_READ_CAPACITY = 0x25;
static constexpr uint8_t CMD_READ = 0x28;
static constexpr uint8_t CMD_WRITE = 0x2A;
static constexpr uint8_t CMD_SYNCHRONIZE_CACHE = 0x35;
static constexpr uint8_t INQUIRY_LENGTH = 36;
static constexpr uint8_t CAPACITY_LENGTH = 8;
static constexpr uint8_t SENSE_LENGTH = 18;
static constexpr uint8_t MIN_SENSE_LENGTH = 13;  // Up to and including the code
// Other systems ask for all pages with this length, and some devices fail on anything else
static constexpr uint8_t MODE_LENGTH = 192;
static constexpr uint8_t MODE_HEADER_LENGTH = 4;
static constexpr uint8_t MODE_ALL_PAGES = 0x3F;
static constexpr uint8_t MODE_WRITE_PROTECT = 0x80;
static constexpr uint8_t DEVICE_TYPE_MASK = 0x1F;
static constexpr uint8_t DEVICE_TYPE_DISK = 0x00;
static constexpr uint8_t SENSE_RESPONSE_DEFERRED = 0x71;
static constexpr uint8_t SENSE_ILLEGAL_REQUEST = 0x05;
static constexpr uint8_t SENSE_DATA_PROTECT = 0x07;
static constexpr uint8_t SENSE_CODE_INVALID_COMMAND = 0x20;
static constexpr uint8_t SENSE_CODE_INVALID_FIELD = 0x24;
static constexpr uint8_t SENSE_CODE_MEDIA_CHANGED = 0x28;
static constexpr uint8_t SENSE_CODE_RESET = 0x29;
static constexpr uint8_t SENSE_CODE_NO_MEDIA = 0x3A;

/// What is left of a timeout that started at start, at least 1 so that a transfer still ends in order
static uint32_t time_left(uint32_t start, uint32_t timeout_ms) {
  const uint32_t elapsed = millis() - start;
  return elapsed < timeout_ms ? timeout_ms - elapsed : 1;
}

// Set up

void ScsiDisk::start_device_(uint16_t in_packet_size, uint32_t max_bulk) {
  this->in_packet_size_ = in_packet_size;
  this->max_bulk_ = max_bulk;
  this->probe_failures_ = 0;
  this->size_warned_ = false;
  this->sync_unsupported_ = false;
  this->ignore_residue_ = false;
  this->mode_sense_failed_ = false;
}

uint32_t ScsiDisk::probe_() {
  uint8_t inquiry[INQUIRY_LENGTH]{};
  const uint8_t inquiry_command[6] = {CMD_INQUIRY, 0, 0, 0, sizeof(inquiry), 0};
  uint32_t received = 0;
  CommandResult result = this->command_(inquiry_command, inquiry, nullptr, sizeof(inquiry), PROBE_TIMEOUT_MS, received);
  if (result == CommandResult::COMMAND_RESULT_OK && received != 0 &&
      (inquiry[0] & DEVICE_TYPE_MASK) != DEVICE_TYPE_DISK) {
    ESP_LOGW(STORAGE_TAG, "Device type 0x%02X is not supported", inquiry[0] & DEVICE_TYPE_MASK);
    return PROBE_NOT_A_DISK;
  }
  if (result == CommandResult::COMMAND_RESULT_OK) {
    const uint8_t ready_command[6] = {CMD_TEST_UNIT_READY};
    result = this->command_(ready_command, nullptr, nullptr, 0, PROBE_TIMEOUT_MS, received);
  }
  if (result == CommandResult::COMMAND_RESULT_OK) {
    // First, because it also clears a "media changed" condition, and the size must be that of the new media
    const bool read_only = this->is_write_protected_();
    result = this->read_geometry_(read_only);
  }
  if (this->has_media())
    return 0;
  // Reading the sense data also clears a "media changed" condition
  Sense sense{};
  if (result == CommandResult::COMMAND_RESULT_CHECK && this->request_sense_(sense, PROBE_TIMEOUT_MS)) {
    if (sense.code == SENSE_CODE_NO_MEDIA) {
      ESP_LOGV(STORAGE_TAG, "No media");
      this->probe_failures_ = 0;
      this->size_warned_ = false;
      return NO_MEDIA_INTERVAL_MS;
    }
    if (sense.code == SENSE_CODE_MEDIA_CHANGED)
      this->size_warned_ = false;
  }
  if (this->probe_failures_ == MAX_PROBE_FAILURES)
    return GIVEN_UP_INTERVAL_MS;
  if (++this->probe_failures_ == MAX_PROBE_FAILURES) {
    ESP_LOGW(STORAGE_TAG, "The device does not get ready (sense key 0x%02X, code 0x%02X)", sense.key, sense.code);
  }
  // Each attempt without an answer holds up the main loop, so make fewer of them
  return result == CommandResult::COMMAND_RESULT_FAILED ? NO_ANSWER_INTERVAL_MS : NOT_READY_INTERVAL_MS;
}

bool ScsiDisk::is_write_protected_() {
  if (this->mode_sense_failed_)
    return false;
  const uint8_t mode_command[6] = {CMD_MODE_SENSE, 0, MODE_ALL_PAGES, 0, MODE_LENGTH, 0};
  // A second time when the answer to the first is that the media was changed
  for (int attempt = 0; attempt != 2; attempt++) {
    uint8_t mode[MODE_LENGTH]{};
    uint32_t received = 0;
    const CommandResult result = this->command_(mode_command, mode, nullptr, sizeof(mode), PROBE_TIMEOUT_MS, received);
    if (result == CommandResult::COMMAND_RESULT_OK)
      return received >= MODE_HEADER_LENGTH && (mode[2] & MODE_WRITE_PROTECT) != 0;
    if (result == CommandResult::COMMAND_RESULT_FAILED) {
      ESP_LOGD(STORAGE_TAG, "Write protection unknown");
      this->mode_sense_failed_ = true;
      break;
    }
    Sense sense{};
    if (!this->request_sense_(sense, PROBE_TIMEOUT_MS) || sense.code != SENSE_CODE_MEDIA_CHANGED)
      break;
  }
  // A device that does not tell refuses the first write
  return false;
}

CommandResult ScsiDisk::read_geometry_(bool read_only) {
  uint8_t capacity[CAPACITY_LENGTH];
  const uint8_t capacity_command[10] = {CMD_READ_CAPACITY};
  uint32_t received = 0;
  const CommandResult result =
      this->command_(capacity_command, capacity, nullptr, sizeof(capacity), PROBE_TIMEOUT_MS, received);
  if (result != CommandResult::COMMAND_RESULT_OK || received != sizeof(capacity))
    return result;
  const uint32_t last_block = encode_uint32(capacity[0], capacity[1], capacity[2], capacity[3]);
  const uint32_t block_size = encode_uint32(capacity[4], capacity[5], capacity[6], capacity[7]);
  if (last_block == UINT32_MAX || block_size < 512 || block_size > 4096 || (block_size & (block_size - 1)) != 0) {
    // It is tried again, for other media in a card reader
    if (!this->size_warned_) {
      ESP_LOGW(STORAGE_TAG, "Not supported: last block %" PRIu32 ", block size %" PRIu32, last_block, block_size);
    }
    this->size_warned_ = true;
    return result;
  }
  this->probe_failures_ = 0;
  this->geometry_.block_size = block_size;
  this->geometry_.read_size = block_size;
  this->geometry_.program_size = block_size;
  this->geometry_.block_count = last_block + 1;
  this->geometry_.flags = storage::BLOCK_FLAG_REMOVABLE | (read_only ? storage::BLOCK_FLAG_READ_ONLY : 0);
  this->unsynced_ = false;
  this->writes_lost_ = false;
  this->mode_sense_failed_ = false;
  this->media_changed_();
  this->set_warning(false);
  ESP_LOGI(STORAGE_TAG, "Ready, %" PRIu32 " MiB%s", static_cast<uint32_t>(this->get_capacity() >> 20),
           read_only ? LOG_STR_LITERAL(", read only") : "");
  return result;
}

void ScsiDisk::drop_media_() {
  if (!this->has_media())
    return;
  this->geometry_.block_count = 0;
  this->media_changed_();
}

void ScsiDisk::lose_media_() {
  this->drop_media_();
  this->on_media_lost();
}

// Commands

CommandResult ScsiDisk::command_(std::span<const uint8_t> command, uint8_t *in, const uint8_t *out, uint32_t len,
                                 uint32_t timeout_ms, uint32_t &received) {
  const uint32_t start = millis();
  received = 0;
  CommandBlock block{.signature = COMMAND_SIGNATURE,
                     .tag = ++this->tag_,
                     .data_length = len,
                     .flags = in != nullptr ? FLAG_IN : uint8_t{0},
                     .lun = 0,
                     .command_length = static_cast<uint8_t>(command.size()),
                     .command = {}};
  memcpy(block.command, command.data(), command.size());
  memcpy(this->buffer_, &block, sizeof(block));
  if (this->transfer(false, sizeof(block), timeout_ms) != TransferResult::TRANSFER_RESULT_OK) {
    this->reset_transport();
    return CommandResult::COMMAND_RESULT_FAILED;
  }

  uint32_t done = 0;
  while (done < len) {
    const uint32_t part = std::min(this->max_bulk_, len - done);
    uint32_t size = part;
    if (in != nullptr) {
      // Whole packets; a short packet ends the transfer
      size = (part + this->in_packet_size_ - 1) / this->in_packet_size_ * this->in_packet_size_;
    } else {
      memcpy(this->buffer_, out + done, part);
    }
    const TransferResult result = this->transfer(in != nullptr, size, time_left(start, timeout_ms));
    // The device ends the data early with a stall; its status follows
    if (result == TransferResult::TRANSFER_RESULT_STALL && this->clear_halt(in != nullptr))
      break;
    if (result != TransferResult::TRANSFER_RESULT_OK) {
      this->reset_transport();
      return CommandResult::COMMAND_RESULT_FAILED;
    }
    const uint32_t actual = std::min(this->transferred_, part);
    if (in != nullptr)
      memcpy(in + done, this->buffer_, actual);
    done += actual;
    if (actual != part)
      break;
  }

  uint32_t residue = 0;
  const CommandResult result = this->read_status_(time_left(start, timeout_ms), residue);
  if (result != CommandResult::COMMAND_RESULT_OK)
    return result;
  // Some devices report a length of missing data that makes no sense. It shows with this reply, which is always
  // complete
  if (residue != 0 && done == len && command[0] == CMD_READ_CAPACITY)
    this->ignore_residue_ = true;
  // A device can fill up its data to the full length; the residue tells how much of it is good
  received = this->ignore_residue_ ? done : std::min(done, len - std::min(residue, len));
  return CommandResult::COMMAND_RESULT_OK;
}

CommandResult ScsiDisk::read_status_(uint32_t timeout_ms, uint32_t &residue) {
  const uint32_t start = millis();
  // One packet: the status is shorter than any packet, or than two of the smallest
  const uint32_t size = std::max<uint32_t>(this->in_packet_size_, 2 * sizeof(uint64_t));
  TransferResult result = this->transfer(true, size, timeout_ms);
  // A stall, or an empty packet that ends the data, can come before the status
  if ((result == TransferResult::TRANSFER_RESULT_STALL && this->clear_halt(true)) ||
      (result == TransferResult::TRANSFER_RESULT_OK && this->transferred_ == 0))
    result = this->transfer(true, size, time_left(start, timeout_ms));
  CommandStatus status{};
  if (result == TransferResult::TRANSFER_RESULT_OK && this->transferred_ == sizeof(status))
    memcpy(&status, this->buffer_, sizeof(status));
  if (status.signature != STATUS_SIGNATURE || status.tag != this->tag_ || status.status > STATUS_FAILED) {
    this->reset_transport();
    return CommandResult::COMMAND_RESULT_FAILED;
  }
  residue = status.residue;
  return status.status == STATUS_FAILED ? CommandResult::COMMAND_RESULT_CHECK : CommandResult::COMMAND_RESULT_OK;
}

bool ScsiDisk::request_sense_(Sense &sense, uint32_t timeout_ms) {
  uint8_t data[SENSE_LENGTH]{};
  const uint8_t sense_command[6] = {CMD_REQUEST_SENSE, 0, 0, 0, sizeof(data), 0};
  uint32_t received = 0;
  if (this->command_(sense_command, data, nullptr, sizeof(data), timeout_ms, received) !=
          CommandResult::COMMAND_RESULT_OK ||
      received < MIN_SENSE_LENGTH)
    return false;
  sense = {.key = static_cast<uint8_t>(data[2] & 0x0F),
           .code = data[12],
           .deferred = (data[0] & 0x7F) == SENSE_RESPONSE_DEFERRED};
  return true;
}

StorageError ScsiDisk::run_(std::span<const uint8_t> command, uint8_t *in, const uint8_t *out, uint32_t len,
                            uint8_t attempts) {
  const uint32_t start = millis();
  for (uint8_t attempt = 1;; attempt++) {
    uint32_t received = 0;
    const CommandResult result = this->command_(command, in, out, len, time_left(start, COMMAND_TIMEOUT_MS), received);
    if (result == CommandResult::COMMAND_RESULT_OK && received == len) {
      this->set_warning(false);
      return StorageError::STORAGE_ERROR_NONE;
    }
    if (!this->is_usable())
      return StorageError::STORAGE_ERROR_NO_MEDIA;
    Sense sense{};
    if (result == CommandResult::COMMAND_RESULT_CHECK) {
      if (!this->request_sense_(sense, PROBE_TIMEOUT_MS)) {
        // It can be other media, which a retry of a write would damage
        ESP_LOGW(STORAGE_TAG, "Command 0x%02X failed, reason unknown", command[0]);
        this->set_warning(true);
        this->lose_media_();
        return StorageError::STORAGE_ERROR_IO;
      }
      if (sense.code == SENSE_CODE_NO_MEDIA || sense.code == SENSE_CODE_MEDIA_CHANGED) {
        ESP_LOGI(STORAGE_TAG, "Media removed");
        this->lose_media_();
        return StorageError::STORAGE_ERROR_NO_MEDIA;
      }
      if (sense.code == SENSE_CODE_RESET && this->unsynced_) {
        ESP_LOGW(STORAGE_TAG, "The device was reset, so data written before can be lost");
        this->writes_lost_ = true;
      }
      // The command that gets this error can belong to another user than the write that it is about
      if (sense.deferred && this->unsynced_)
        this->writes_lost_ = true;
      if (sense.key == SENSE_DATA_PROTECT)
        return StorageError::STORAGE_ERROR_READ_ONLY;
      if (command[0] == CMD_SYNCHRONIZE_CACHE && sense.key == SENSE_ILLEGAL_REQUEST && !sense.deferred &&
          (sense.code == SENSE_CODE_INVALID_COMMAND || sense.code == SENSE_CODE_INVALID_FIELD))
        return StorageError::STORAGE_ERROR_INVALID;
    }
    ESP_LOGW(STORAGE_TAG, "Command 0x%02X for %" PRIu32 " bytes failed (attempt %u, sense key 0x%02X, code 0x%02X)",
             command[0], len, attempt, sense.key, sense.code);
    const bool time_is_up = millis() - start >= COMMAND_TIMEOUT_MS;
    // A deferred error is about data that an earlier write reported as stored, so a retry would hide it
    if (attempt != attempts && !sense.deferred && !time_is_up)
      continue;
    this->set_warning(true);
    if (!time_is_up || result == CommandResult::COMMAND_RESULT_CHECK)
      return StorageError::STORAGE_ERROR_IO;
    // Set it up again, so that further calls fail at once until it answers
    this->lose_media_();
    return StorageError::STORAGE_ERROR_TIMEOUT;
  }
}

// Storage

StorageError ScsiDisk::transfer_blocks_(uint32_t block, uint8_t *in, const uint8_t *out, uint32_t len) {
  while (len != 0) {
    const uint32_t count = std::min(len / this->geometry_.block_size, MAX_BLOCKS);
    const uint32_t size = count * this->geometry_.block_size;
    uint8_t command[10] = {in != nullptr ? CMD_READ : CMD_WRITE};
    put_be32(&command[2], block);
    put_be16(&command[7], count);
    const StorageError err = this->run_(command, in, out, size, MAX_ATTEMPTS);
    if (err != StorageError::STORAGE_ERROR_NONE)
      return err;
    if (out != nullptr)
      this->unsynced_ = true;
    block += count;
    len -= size;
    if (in != nullptr) {
      in += size;
    } else {
      out += size;
    }
  }
  return StorageError::STORAGE_ERROR_NONE;
}

StorageError ScsiDisk::device_read(uint32_t block, uint32_t offset, void *buf, uint32_t len) {
  return this->transfer_blocks_(block + offset / this->geometry_.block_size, static_cast<uint8_t *>(buf), nullptr, len);
}

StorageError ScsiDisk::device_program(uint32_t block, uint32_t offset, const void *buf, uint32_t len) {
  return this->transfer_blocks_(block + offset / this->geometry_.block_size, nullptr, static_cast<const uint8_t *>(buf),
                                len);
}

StorageError ScsiDisk::device_sync() {
  StorageError err = StorageError::STORAGE_ERROR_NONE;
  if (!this->sync_unsupported_) {
    const uint8_t sync_command[10] = {CMD_SYNCHRONIZE_CACHE};
    // One attempt: after a failure the device can have dropped the data, and a second one would then succeed
    err = this->run_(sync_command, nullptr, nullptr, 0, 1);
    if (err == StorageError::STORAGE_ERROR_INVALID) {
      // The command is optional
      this->sync_unsupported_ = true;
      err = StorageError::STORAGE_ERROR_NONE;
    }
  }
  // This call reports whatever happened to the earlier writes
  this->unsynced_ = false;
  const bool lost = std::exchange(this->writes_lost_, false);
  return lost && err == StorageError::STORAGE_ERROR_NONE ? StorageError::STORAGE_ERROR_IO : err;
}

}  // namespace esphome::usb_host
