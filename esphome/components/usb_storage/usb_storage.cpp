#include "usb_storage.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include <algorithm>
#include <cinttypes>
#include <cstring>
#include <mutex>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::usb_storage {

ESPHOME_LOG_TAG(TAG, "usb_storage");

using storage::StorageError;

static constexpr size_t BULK_BUFFER_SIZE = 8192;
static constexpr uint32_t MAX_PACKETS = 127;  // The most the USB controller takes in one transfer
static constexpr uint32_t MAX_BLOCKS = 128;   // Some devices fail on longer commands
static constexpr uint8_t MAX_ATTEMPTS = 3;
static constexpr uint32_t COMMAND_TIMEOUT_MS = 5000;
static constexpr uint32_t CONTROL_TIMEOUT_MS = 1000;
// Commands of the set up run on the main loop, and are repeated when the device needs more time
static constexpr uint32_t PROBE_TIMEOUT_MS = 500;
static constexpr uint32_t PROBE_INTERVAL_MS = 250;
static constexpr uint32_t NO_MEDIA_INTERVAL_MS = 1000;
static constexpr uint32_t FAILED_INTERVAL_MS = 10000;
static constexpr uint8_t MAX_PROBE_FAILURES = 20;

// Bulk-only transport
static constexpr uint8_t SUBCLASS_SCSI = 0x06;
static constexpr uint8_t PROTOCOL_BULK_ONLY = 0x50;
static constexpr uint8_t REQUEST_RESET = 0xFF;
static constexpr uint32_t COMMAND_SIGNATURE = 0x43425355;
static constexpr uint32_t STATUS_SIGNATURE = 0x53425355;
static constexpr uint8_t STATUS_PASSED = 0;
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
static constexpr uint8_t CMD_READ_CAPACITY = 0x25;
static constexpr uint8_t CMD_READ = 0x28;
static constexpr uint8_t CMD_WRITE = 0x2A;
static constexpr uint8_t CMD_SYNCHRONIZE_CACHE = 0x35;
static constexpr uint8_t INQUIRY_LENGTH = 36;
static constexpr uint8_t SENSE_LENGTH = 18;
static constexpr uint8_t DEVICE_TYPE_MASK = 0x1F;
static constexpr uint8_t DEVICE_TYPE_DISK = 0x00;
static constexpr uint8_t SENSE_NOT_READY = 0x02;
static constexpr uint8_t SENSE_ILLEGAL_REQUEST = 0x05;
static constexpr uint8_t SENSE_UNIT_ATTENTION = 0x06;
static constexpr uint8_t SENSE_DATA_PROTECT = 0x07;
static constexpr uint8_t SENSE_CODE_MEDIA_CHANGED = 0x28;
static constexpr uint8_t SENSE_CODE_NO_MEDIA = 0x3A;

// Setup

void USBStorage::setup() {
  this->geometry_.flags = storage::BLOCK_FLAG_REMOVABLE;
  USBClient::setup();
  if (this->is_failed())
    return;
  this->bulk_done_ = xSemaphoreCreateBinary();
  this->control_done_ = xSemaphoreCreateBinary();
  if (this->bulk_done_ == nullptr || this->control_done_ == nullptr ||
      usb_host_transfer_alloc(BULK_BUFFER_SIZE, 0, &this->bulk_transfer_) != ESP_OK ||
      usb_host_transfer_alloc(usb_host::SETUP_PACKET_SIZE, 0, &this->control_transfer_) != ESP_OK) {
    this->mark_failed(LOG_STR("Transfer alloc failed"));
    return;
  }
  this->bulk_transfer_->callback = transfer_done_cb;
  this->bulk_transfer_->context = this->bulk_done_;
  this->control_transfer_->callback = transfer_done_cb;
  this->control_transfer_->context = this->control_done_;
}

void USBStorage::dump_config() {
  ESP_LOGCONFIG(TAG, "USB storage:");
  USBClient::dump_config();
  this->dump_geometry_(TAG);
}

void USBStorage::loop() {
  if (this->media_lost_.exchange(false) && this->usable_.load())
    this->probe_in_(0);
  USBClient::loop();
}

bool USBStorage::find_interface_() {
  const usb_config_desc_t *config;
  if (usb_host_get_active_config_descriptor(this->device_handle_, &config) != ESP_OK)
    return false;
  bool found = false;
  this->in_endpoint_ = this->out_endpoint_ = 0;
  uint16_t out_packet_size = 0;
  int offset = 0;
  const auto *descriptor = reinterpret_cast<const usb_standard_desc_t *>(config);
  while ((descriptor = usb_parse_next_descriptor(descriptor, config->wTotalLength, &offset)) != nullptr) {
    if (descriptor->bDescriptorType == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
      if (found)
        break;
      const auto *interface = reinterpret_cast<const usb_intf_desc_t *>(descriptor);
      found = interface->bInterfaceClass == USB_CLASS_MASS_STORAGE && interface->bInterfaceSubClass == SUBCLASS_SCSI &&
              interface->bInterfaceProtocol == PROTOCOL_BULK_ONLY && interface->bAlternateSetting == 0;
      this->interface_ = interface->bInterfaceNumber;
    } else if (found && descriptor->bDescriptorType == USB_B_DESCRIPTOR_TYPE_ENDPOINT) {
      const auto *endpoint = reinterpret_cast<const usb_ep_desc_t *>(descriptor);
      if (USB_EP_DESC_GET_XFERTYPE(endpoint) != USB_TRANSFER_TYPE_BULK)
        continue;
      if (USB_EP_DESC_GET_EP_DIR(endpoint)) {
        this->in_endpoint_ = endpoint->bEndpointAddress;
        this->in_packet_size_ = USB_EP_DESC_GET_MPS(endpoint);
      } else {
        this->out_endpoint_ = endpoint->bEndpointAddress;
        out_packet_size = USB_EP_DESC_GET_MPS(endpoint);
      }
    }
  }
  if (this->in_endpoint_ == 0 || this->out_endpoint_ == 0 || this->in_packet_size_ == 0 || out_packet_size == 0)
    return false;
  // Whole packets in both directions. A bulk packet is 8 to 512 bytes, so 512 is a multiple of all of them
  const uint32_t packets = MAX_PACKETS * std::min(this->in_packet_size_, out_packet_size);
  this->max_bulk_ = std::min<uint32_t>(BULK_BUFFER_SIZE, packets - packets % 512);
  return true;
}

void USBStorage::on_connected() {
  if (!this->find_interface_()) {
    ESP_LOGD(TAG, "Not a storage device");
    this->disconnect();
    return;
  }
  const esp_err_t err = usb_host_interface_claim(this->handle_, this->device_handle_, this->interface_, 0);
  if (err != ESP_OK) {
    // Another entry uses it
    ESP_LOGD(TAG, "Interface %u not claimed: %s", this->interface_, esp_err_to_name(err));
    this->disconnect();
    return;
  }
  this->claimed_ = true;
  this->sync_unsupported_ = false;
  this->control_stuck_ = false;
  this->probe_failures_ = 0;
  this->media_lost_.store(false);
  this->usable_.store(true);
  this->probe_in_(0);
}

void USBStorage::on_disconnected() {
  this->usable_.store(false);
  this->cancel_timeout(PROBE_TIMEOUT_ID);
  if (this->claimed_) {
    // Another task can be in a transfer. It ends once its transfers are cancelled
    while (!this->mutex_.try_lock()) {
      this->cancel_transfers_();
      usb_host_lib_handle_events(0, nullptr);
      arch_feed_wdt();
      delay(1);
    }
    if (this->control_stuck_)
      this->wait_done_(this->control_done_, PROBE_TIMEOUT_MS);
    if (this->has_media()) {
      ESP_LOGI(TAG, "Removed");
      this->drop_media_();
    }
    this->mutex_.unlock();
    usb_host_interface_release(this->handle_, this->device_handle_, this->interface_);
    this->claimed_ = false;
  }
  USBClient::on_disconnected();
}

void USBStorage::probe_in_(uint32_t delay_ms) {
  this->set_timeout(PROBE_TIMEOUT_ID, delay_ms, [this]() { this->probe_(); });
}

void USBStorage::probe_() {
  const std::unique_lock lock{this->mutex_, std::try_to_lock};
  if (!lock.owns_lock()) {
    this->probe_in_(PROBE_INTERVAL_MS);
    return;
  }
  uint8_t inquiry[INQUIRY_LENGTH]{};
  const uint8_t inquiry_command[6] = {CMD_INQUIRY, 0, 0, 0, sizeof(inquiry), 0};
  CommandResult result = this->command_(inquiry_command, inquiry, nullptr, sizeof(inquiry), PROBE_TIMEOUT_MS);
  if (result == CommandResult::COMMAND_RESULT_OK && (inquiry[0] & DEVICE_TYPE_MASK) != DEVICE_TYPE_DISK) {
    ESP_LOGW(TAG, "Device type 0x%02X is not supported", inquiry[0] & DEVICE_TYPE_MASK);
    return;
  }
  if (result == CommandResult::COMMAND_RESULT_OK) {
    const uint8_t ready_command[6] = {CMD_TEST_UNIT_READY};
    result = this->command_(ready_command, nullptr, nullptr, 0, PROBE_TIMEOUT_MS);
  }
  if (result == CommandResult::COMMAND_RESULT_OK && this->read_geometry_())
    return;
  // Reading the sense data also clears a "media changed" condition
  Sense sense{};
  if (result == CommandResult::COMMAND_RESULT_CHECK && this->request_sense_(sense, PROBE_TIMEOUT_MS) &&
      sense.key == SENSE_NOT_READY && sense.code == SENSE_CODE_NO_MEDIA) {
    ESP_LOGV(TAG, "No media");
    this->probe_failures_ = 0;
    this->probe_in_(NO_MEDIA_INTERVAL_MS);
    return;
  }
  if (this->probe_failures_ < MAX_PROBE_FAILURES && ++this->probe_failures_ == MAX_PROBE_FAILURES) {
    ESP_LOGW(TAG, "The device does not get ready (sense key 0x%02X, code 0x%02X)", sense.key, sense.code);
  }
  this->probe_in_(this->probe_failures_ < MAX_PROBE_FAILURES ? PROBE_INTERVAL_MS : FAILED_INTERVAL_MS);
}

bool USBStorage::read_geometry_() {
  uint8_t capacity[8];
  const uint8_t capacity_command[10] = {CMD_READ_CAPACITY};
  uint32_t received = 0;
  if (this->command_(capacity_command, capacity, nullptr, sizeof(capacity), PROBE_TIMEOUT_MS, &received) !=
          CommandResult::COMMAND_RESULT_OK ||
      received != sizeof(capacity))
    return false;
  const uint32_t last_block = encode_uint32(capacity[0], capacity[1], capacity[2], capacity[3]);
  const uint32_t block_size = encode_uint32(capacity[4], capacity[5], capacity[6], capacity[7]);
  if (last_block == UINT32_MAX || block_size < 512 || block_size > 4096 || (block_size & (block_size - 1)) != 0) {
    // It is tried again, for other media in a card reader
    if (this->probe_failures_ == 0) {
      ESP_LOGW(TAG, "Not supported: last block %" PRIu32 ", block size %" PRIu32, last_block, block_size);
    }
    return false;
  }
  this->probe_failures_ = 0;
  this->geometry_.block_size = block_size;
  this->geometry_.read_size = block_size;
  this->geometry_.program_size = block_size;
  this->geometry_.block_count = last_block + 1;
  this->media_changed_();
  ESP_LOGI(TAG, "Ready, %" PRIu32 " MiB", static_cast<uint32_t>(this->get_capacity() >> 20));
  return true;
}

void USBStorage::drop_media_() {
  if (!this->has_media())
    return;
  this->geometry_.block_count = 0;
  this->media_changed_();
}

// Transfers

// USB task
void USBStorage::transfer_done_cb(usb_transfer_t *transfer) {
  xSemaphoreGive(static_cast<SemaphoreHandle_t>(transfer->context));
}

bool USBStorage::wait_done_(SemaphoreHandle_t done, uint32_t timeout_ms) {
  if (!is_main_loop_thread())
    return xSemaphoreTake(done, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
  const uint32_t start = millis();
  while (xSemaphoreTake(done, 1) != pdTRUE) {
    if (millis() - start >= timeout_ms)
      return false;
    usb_host_lib_handle_events(0, nullptr);
    arch_feed_wdt();
  }
  return true;
}

TransferResult USBStorage::transfer_(uint8_t endpoint, uint32_t len, uint32_t timeout_ms) {
  usb_transfer_t *transfer = this->bulk_transfer_;
  if (!this->usable_.load() || this->control_stuck_)
    return TransferResult::TRANSFER_RESULT_FAILED;
  transfer->device_handle = this->device_handle_;
  transfer->bEndpointAddress = endpoint;
  transfer->num_bytes = static_cast<int>(len);
  xSemaphoreTake(this->bulk_done_, 0);
  if (usb_host_transfer_submit(transfer) != ESP_OK)
    return TransferResult::TRANSFER_RESULT_FAILED;
  if (!this->wait_done_(this->bulk_done_, timeout_ms)) {
    ESP_LOGW(TAG, "No answer from the device");
    // The transfer comes back once the endpoint is flushed
    usb_host_endpoint_halt(this->device_handle_, endpoint);
    usb_host_endpoint_flush(this->device_handle_, endpoint);
    xSemaphoreTake(this->bulk_done_, portMAX_DELAY);
    return TransferResult::TRANSFER_RESULT_FAILED;
  }
  switch (transfer->status) {
    case USB_TRANSFER_STATUS_COMPLETED:
      return TransferResult::TRANSFER_RESULT_OK;
    case USB_TRANSFER_STATUS_STALL:
      return TransferResult::TRANSFER_RESULT_STALL;
    default:
      return TransferResult::TRANSFER_RESULT_FAILED;
  }
}

void USBStorage::cancel_transfers_() {
  for (const uint8_t endpoint : {this->in_endpoint_, this->out_endpoint_}) {
    usb_host_endpoint_halt(this->device_handle_, endpoint);
    usb_host_endpoint_flush(this->device_handle_, endpoint);
  }
}

bool USBStorage::control_request_(uint8_t type, uint8_t request, uint16_t index) {
  if (!this->usable_.load() || this->control_stuck_)
    return false;
  usb_transfer_t *transfer = this->control_transfer_;
  auto *setup = reinterpret_cast<usb_setup_packet_t *>(transfer->data_buffer);
  *setup = {};
  setup->bmRequestType = type;
  setup->bRequest = request;
  setup->wIndex = index;
  transfer->device_handle = this->device_handle_;
  transfer->bEndpointAddress = 0;
  transfer->num_bytes = usb_host::SETUP_PACKET_SIZE;
  xSemaphoreTake(this->control_done_, 0);
  if (usb_host_transfer_submit_control(this->handle_, transfer) != ESP_OK)
    return false;
  if (!this->wait_done_(this->control_done_, CONTROL_TIMEOUT_MS)) {
    ESP_LOGE(TAG, "The device stopped answering; unplug it to use it again");
    this->control_stuck_ = true;
    return false;
  }
  return transfer->status == USB_TRANSFER_STATUS_COMPLETED;
}

bool USBStorage::clear_halt_(uint8_t endpoint) {
  // Halting an endpoint that an error has already halted fails, which does not matter
  usb_host_endpoint_halt(this->device_handle_, endpoint);
  usb_host_endpoint_flush(this->device_handle_, endpoint);
#ifdef USB_HOST_RESET_ENDPOINT_PID_SUPPORTED
  // The request below makes the device start again with DATA0
  usb_host_endpoint_reset_data_toggle(this->device_handle_, endpoint);
#endif
  usb_host_endpoint_clear(this->device_handle_, endpoint);
  // The feature number of ENDPOINT_HALT is 0
  return this->control_request_(usb_host::USB_DIR_OUT | usb_host::USB_TYPE_STANDARD | usb_host::USB_RECIP_ENDPOINT,
                                USB_B_REQUEST_CLEAR_FEATURE, endpoint);
}

void USBStorage::reset_transport_() {
  if (!this->usable_.load())
    return;
  this->control_request_(usb_host::USB_DIR_OUT | usb_host::USB_TYPE_CLASS | usb_host::USB_RECIP_INTERFACE,
                         REQUEST_RESET, this->interface_);
  this->clear_halt_(this->in_endpoint_);
  this->clear_halt_(this->out_endpoint_);
}

// Commands

CommandResult USBStorage::command_(std::span<const uint8_t> command, uint8_t *in, const uint8_t *out, uint32_t len,
                                   uint32_t timeout_ms, uint32_t *received) {
  uint8_t *buffer = this->bulk_transfer_->data_buffer;
  CommandBlock block{.signature = COMMAND_SIGNATURE,
                     .tag = ++this->tag_,
                     .data_length = len,
                     .flags = in != nullptr ? usb_host::USB_DIR_IN : usb_host::USB_DIR_OUT,
                     .lun = 0,
                     .command_length = static_cast<uint8_t>(command.size()),
                     .command = {}};
  memcpy(block.command, command.data(), command.size());
  memcpy(buffer, &block, sizeof(block));
  if (this->transfer_(this->out_endpoint_, sizeof(block), timeout_ms) != TransferResult::TRANSFER_RESULT_OK) {
    this->reset_transport_();
    return CommandResult::COMMAND_RESULT_FAILED;
  }

  const uint8_t endpoint = in != nullptr ? this->in_endpoint_ : this->out_endpoint_;
  uint32_t done = 0;
  while (done < len) {
    const uint32_t part = std::min(this->max_bulk_, len - done);
    uint32_t size = part;
    if (in != nullptr) {
      // Whole packets; a short packet ends the transfer
      size = usb_round_up_to_mps(part, this->in_packet_size_);
    } else {
      memcpy(buffer, out + done, part);
    }
    const TransferResult result = this->transfer_(endpoint, size, timeout_ms);
    if (result == TransferResult::TRANSFER_RESULT_FAILED) {
      this->reset_transport_();
      return CommandResult::COMMAND_RESULT_FAILED;
    }
    if (result == TransferResult::TRANSFER_RESULT_STALL) {
      // The device ends the data early this way; its status follows
      if (!this->clear_halt_(endpoint)) {
        this->reset_transport_();
        return CommandResult::COMMAND_RESULT_FAILED;
      }
      break;
    }
    const uint32_t actual = std::min<uint32_t>(this->bulk_transfer_->actual_num_bytes, part);
    if (in != nullptr)
      memcpy(in + done, buffer, actual);
    done += actual;
    if (actual != part)
      break;
  }
  if (received != nullptr)
    *received = done;
  return this->read_status_(timeout_ms, out != nullptr ? len : 0);
}

// written is the length of the data that the device must have taken
CommandResult USBStorage::read_status_(uint32_t timeout_ms, uint32_t written) {
  const uint32_t size = usb_round_up_to_mps(sizeof(CommandStatus), this->in_packet_size_);
  TransferResult result = this->transfer_(this->in_endpoint_, size, timeout_ms);
  if (result == TransferResult::TRANSFER_RESULT_STALL && this->clear_halt_(this->in_endpoint_))
    result = this->transfer_(this->in_endpoint_, size, timeout_ms);
  CommandStatus status{};
  if (result == TransferResult::TRANSFER_RESULT_OK && this->bulk_transfer_->actual_num_bytes == sizeof(status))
    memcpy(&status, this->bulk_transfer_->data_buffer, sizeof(status));
  if (status.signature != STATUS_SIGNATURE || status.tag != this->tag_ || status.status > STATUS_FAILED) {
    this->reset_transport_();
    return CommandResult::COMMAND_RESULT_FAILED;
  }
  if (status.status == STATUS_FAILED)
    return CommandResult::COMMAND_RESULT_CHECK;
  if (written != 0 && status.residue != 0) {
    ESP_LOGW(TAG, "%" PRIu32 " of %" PRIu32 " bytes were not written", status.residue, written);
    return CommandResult::COMMAND_RESULT_FAILED;
  }
  return CommandResult::COMMAND_RESULT_OK;
}

bool USBStorage::request_sense_(Sense &sense, uint32_t timeout_ms) {
  uint8_t data[SENSE_LENGTH]{};
  const uint8_t sense_command[6] = {CMD_REQUEST_SENSE, 0, 0, 0, sizeof(data), 0};
  if (this->command_(sense_command, data, nullptr, sizeof(data), timeout_ms) != CommandResult::COMMAND_RESULT_OK)
    return false;
  sense = {.key = static_cast<uint8_t>(data[2] & 0x0F), .code = data[12]};
  return true;
}

// Storage

StorageError USBStorage::transfer_blocks_(uint32_t block, uint8_t *in, const uint8_t *out, uint32_t count) {
  uint8_t command[10] = {in != nullptr ? CMD_READ : CMD_WRITE};
  put_be32(&command[2], block);
  put_be16(&command[7], count);
  const uint32_t len = count * this->geometry_.block_size;
  for (uint8_t attempt = 1; attempt <= MAX_ATTEMPTS; attempt++) {
    uint32_t received = 0;
    const CommandResult result = this->command_(command, in, out, len, COMMAND_TIMEOUT_MS, &received);
    if (result == CommandResult::COMMAND_RESULT_OK && received == len)
      return StorageError::STORAGE_ERROR_NONE;
    if (!this->usable_.load())
      return StorageError::STORAGE_ERROR_NO_MEDIA;
    Sense sense{};
    if (result == CommandResult::COMMAND_RESULT_CHECK && this->request_sense_(sense, COMMAND_TIMEOUT_MS)) {
      if (sense.code == SENSE_CODE_NO_MEDIA ||
          (sense.key == SENSE_UNIT_ATTENTION && sense.code == SENSE_CODE_MEDIA_CHANGED)) {
        ESP_LOGI(TAG, "Media removed");
        this->drop_media_();
        this->media_lost_.store(true);
        this->enable_loop_soon_any_context();
        return StorageError::STORAGE_ERROR_NO_MEDIA;
      }
      if (sense.key == SENSE_DATA_PROTECT)
        return StorageError::STORAGE_ERROR_READ_ONLY;
    }
    ESP_LOGW(TAG, "%s %" PRIu32 " blocks at %" PRIu32 " failed (attempt %u, sense key 0x%02X, code 0x%02X)",
             in != nullptr ? LOG_STR_LITERAL("Reading") : LOG_STR_LITERAL("Writing"), count, block, attempt, sense.key,
             sense.code);
  }
  return StorageError::STORAGE_ERROR_IO;
}

StorageError USBStorage::device_read(uint32_t block, uint32_t offset, void *buf, uint32_t len) {
  block += offset / this->geometry_.block_size;
  auto *data = static_cast<uint8_t *>(buf);
  for (uint32_t left = len / this->geometry_.block_size; left != 0;) {
    const uint32_t count = std::min(left, MAX_BLOCKS);
    const StorageError err = this->transfer_blocks_(block, data, nullptr, count);
    if (err != StorageError::STORAGE_ERROR_NONE)
      return err;
    block += count;
    data += count * this->geometry_.block_size;
    left -= count;
  }
  return StorageError::STORAGE_ERROR_NONE;
}

StorageError USBStorage::device_program(uint32_t block, uint32_t offset, const void *buf, uint32_t len) {
  block += offset / this->geometry_.block_size;
  const auto *data = static_cast<const uint8_t *>(buf);
  for (uint32_t left = len / this->geometry_.block_size; left != 0;) {
    const uint32_t count = std::min(left, MAX_BLOCKS);
    const StorageError err = this->transfer_blocks_(block, nullptr, data, count);
    if (err != StorageError::STORAGE_ERROR_NONE)
      return err;
    block += count;
    data += count * this->geometry_.block_size;
    left -= count;
  }
  return StorageError::STORAGE_ERROR_NONE;
}

StorageError USBStorage::device_sync() {
  if (this->sync_unsupported_)
    return StorageError::STORAGE_ERROR_NONE;
  const uint8_t sync_command[10] = {CMD_SYNCHRONIZE_CACHE};
  const CommandResult result = this->command_(sync_command, nullptr, nullptr, 0, COMMAND_TIMEOUT_MS);
  if (result == CommandResult::COMMAND_RESULT_OK)
    return StorageError::STORAGE_ERROR_NONE;
  Sense sense{};
  if (result == CommandResult::COMMAND_RESULT_CHECK && this->request_sense_(sense, COMMAND_TIMEOUT_MS) &&
      sense.key == SENSE_ILLEGAL_REQUEST) {
    // Optional; a device without it has no cache to write out
    this->sync_unsupported_ = true;
    return StorageError::STORAGE_ERROR_NONE;
  }
  return StorageError::STORAGE_ERROR_IO;
}

}  // namespace esphome::usb_storage

#endif
