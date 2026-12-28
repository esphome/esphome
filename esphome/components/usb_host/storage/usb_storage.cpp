#include "usb_storage.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include <algorithm>
#include <bit>
#include <mutex>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::usb_host {

ESPHOME_LOG_TAG(STORAGE_TAG, "usb_host.storage");

static constexpr size_t BULK_BUFFER_SIZE = 8192;
static constexpr uint32_t MAX_PACKETS = 127;  // The most the USB controller takes in one transfer
static constexpr uint32_t CONTROL_TIMEOUT_MS = 500;
static constexpr uint32_t BUSY_INTERVAL_MS = 250;

static constexpr uint8_t SUBCLASS_SCSI = 0x06;
static constexpr uint8_t PROTOCOL_BULK_ONLY = 0x50;
static constexpr uint8_t REQUEST_RESET = 0xFF;

void USBStorage::setup() {
  USBClient::setup();
  if (this->is_failed())
    return;
  this->bulk_done_ = xSemaphoreCreateBinary();
  this->control_done_ = xSemaphoreCreateBinary();
  if (this->bulk_done_ == nullptr || this->control_done_ == nullptr ||
      usb_host_transfer_alloc(BULK_BUFFER_SIZE, 0, &this->bulk_transfer_) != ESP_OK ||
      usb_host_transfer_alloc(SETUP_PACKET_SIZE, 0, &this->control_transfer_) != ESP_OK) {
    this->mark_failed(LOG_STR("Transfer alloc failed"));
    return;
  }
  this->bulk_transfer_->callback = transfer_done_cb;
  this->bulk_transfer_->context = this->bulk_done_;
  this->control_transfer_->callback = transfer_done_cb;
  this->control_transfer_->context = this->control_done_;
  this->buffer_ = this->bulk_transfer_->data_buffer;
}

void USBStorage::dump_config() {
  ESP_LOGCONFIG(STORAGE_TAG, "USB storage:");
  USBClient::dump_config();
  this->dump_geometry_(STORAGE_TAG);
}

void USBStorage::loop() {
  if (this->warning_changed_.exchange(false))
    this->set_warning(this->warning_.load());
  if (this->media_lost_.exchange(false) && this->usable_.load())
    this->probe_in_(0);
  USBClient::loop();
}

static bool is_bulk_packet_size(uint16_t size) { return size >= 8 && size <= 512 && std::has_single_bit(size); }

bool USBStorage::find_interface_() {
  const usb_config_desc_t *config;
  const esp_err_t err = usb_host_get_active_config_descriptor(this->device_handle_, &config);
  if (err != ESP_OK) {
    ESP_LOGW(STORAGE_TAG, "Descriptor not read: %s", esp_err_to_name(err));
    return false;
  }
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
        this->packet_size_ = USB_EP_DESC_GET_MPS(endpoint);
      } else {
        this->out_endpoint_ = endpoint->bEndpointAddress;
        out_packet_size = USB_EP_DESC_GET_MPS(endpoint);
      }
    }
  }
  if (this->in_endpoint_ == 0 || this->out_endpoint_ == 0 || !is_bulk_packet_size(this->packet_size_) ||
      !is_bulk_packet_size(out_packet_size))
    return false;
  // Whole packets in both directions; 512 is a multiple of all sizes
  const uint32_t packets = MAX_PACKETS * std::min(this->packet_size_, out_packet_size);
  this->max_bulk_size_ = std::min<uint32_t>(BULK_BUFFER_SIZE, packets - packets % 512);
  return true;
}

void USBStorage::on_connected() {
  if (!this->find_interface_()) {
    ESP_LOGD(STORAGE_TAG, "Not a storage device");
    this->disconnect();
    return;
  }
  const esp_err_t err = usb_host_interface_claim(this->handle_, this->device_handle_, this->interface_, 0);
  if (err != ESP_OK) {
    ESP_LOGW(STORAGE_TAG, "Interface %u not claimed: %s", this->interface_, esp_err_to_name(err));
    this->disconnect();
    return;
  }
  this->claimed_ = true;
  this->reset_needed_ = false;
  this->start_device_(this->packet_size_, this->max_bulk_size_);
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
    if (this->control_pending_ && this->wait_done_(this->control_done_, CONTROL_TIMEOUT_MS))
      this->control_pending_ = false;
    if (this->has_media()) {
      ESP_LOGI(STORAGE_TAG, "Removed");
      this->drop_media_();
    }
    this->mutex_.unlock();
    const esp_err_t err = usb_host_interface_release(this->handle_, this->device_handle_, this->interface_);
    if (err != ESP_OK) {
      ESP_LOGW(STORAGE_TAG, "Interface %u not released: %s", this->interface_, esp_err_to_name(err));
    }
    this->claimed_ = false;
  }
  this->set_warning(false);
  USBClient::on_disconnected();
}

void USBStorage::probe_in_(uint32_t delay_ms) {
  this->set_timeout(PROBE_TIMEOUT_ID, delay_ms, [this]() { this->probe_step_(); });
}

void USBStorage::probe_step_() {
  uint32_t next = BUSY_INTERVAL_MS;
  {
    const std::unique_lock lock{this->mutex_, std::try_to_lock};
    if (lock.owns_lock())
      next = this->probe_();
  }
  if (next == PROBE_NOT_A_DISK) {
    // Leave it, and try the other devices behind a hub
    this->disconnect();
    this->enable_loop();
  } else if (next != 0) {
    this->probe_in_(next);
  }
}

void USBStorage::on_media_lost() {
  this->media_lost_.store(true);
  this->enable_loop_soon_any_context();
}

void USBStorage::set_warning(bool warning) {
  const bool changed = this->warning_.exchange(warning) != warning;
  // The status flags share a field with the loop state, which only the main loop may change
  if (!is_main_loop_thread()) {
    if (changed) {
      this->warning_changed_.store(true);
      this->enable_loop_soon_any_context();
    }
    return;
  }
  if (warning) {
    this->status_set_warning();
  } else {
    this->status_clear_warning();
  }
}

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

TransferResult USBStorage::transfer(bool in, uint32_t len, uint32_t timeout_ms) {
  if (!this->usable_.load() || !this->control_ready_())
    return TransferResult::TRANSFER_RESULT_FAILED;
  // Not during the recovery itself, which sends no bulk transfers
  if (this->reset_needed_) {
    this->reset_transport();
    if (this->reset_needed_)
      return TransferResult::TRANSFER_RESULT_FAILED;
  }
  const uint8_t endpoint = in ? this->in_endpoint_ : this->out_endpoint_;
  usb_transfer_t *transfer = this->bulk_transfer_;
  transfer->device_handle = this->device_handle_;
  transfer->bEndpointAddress = endpoint;
  transfer->num_bytes = static_cast<int>(len);
  xSemaphoreTake(this->bulk_done_, 0);
  const esp_err_t err = usb_host_transfer_submit(transfer);
  if (err != ESP_OK) {
    ESP_LOGW(STORAGE_TAG, "Transfer not sent: %s", esp_err_to_name(err));
    return TransferResult::TRANSFER_RESULT_FAILED;
  }
  if (!this->wait_done_(this->bulk_done_, timeout_ms)) {
    ESP_LOGW(STORAGE_TAG, "No answer from the device");
    // The transfer comes back once the endpoint is flushed. Its buffer is in use until then, so there is no time limit
    usb_host_endpoint_halt(this->device_handle_, endpoint);
    usb_host_endpoint_flush(this->device_handle_, endpoint);
    xSemaphoreTake(this->bulk_done_, portMAX_DELAY);
    return TransferResult::TRANSFER_RESULT_FAILED;
  }
  this->transferred_ = transfer->actual_num_bytes;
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

bool USBStorage::control_ready_() {
  if (this->control_pending_ && this->wait_done_(this->control_done_, 0))
    this->control_pending_ = false;
  return !this->control_pending_;
}

bool USBStorage::control_request_(uint8_t type, uint8_t request, uint16_t index) {
  if (!this->usable_.load())
    return false;
  if (!this->control_ready_()) {
    this->reset_needed_ = true;
    return false;
  }
  usb_transfer_t *transfer = this->control_transfer_;
  auto *setup = reinterpret_cast<usb_setup_packet_t *>(transfer->data_buffer);
  *setup = {};
  setup->bmRequestType = type;
  setup->bRequest = request;
  setup->wIndex = index;
  transfer->device_handle = this->device_handle_;
  transfer->bEndpointAddress = 0;
  transfer->num_bytes = SETUP_PACKET_SIZE;
  xSemaphoreTake(this->control_done_, 0);
  esp_err_t err = usb_host_transfer_submit_control(this->handle_, transfer);
  if (err != ESP_OK) {
    // After a refused request, the library needs a moment before it takes the next one
    delay(2);
    err = usb_host_transfer_submit_control(this->handle_, transfer);
  }
  if (err != ESP_OK) {
    this->reset_needed_ = true;
    return false;
  }
  if (!this->wait_done_(this->control_done_, CONTROL_TIMEOUT_MS)) {
    // Also happens when another task waits here while the main loop is busy. The answer can still come
    ESP_LOGW(STORAGE_TAG, "No answer to request 0x%02X", request);
    this->control_pending_ = true;
    this->reset_needed_ = true;
    return false;
  }
  return transfer->status == USB_TRANSFER_STATUS_COMPLETED;
}

bool USBStorage::clear_halt(bool in) {
  const uint8_t endpoint = in ? this->in_endpoint_ : this->out_endpoint_;
  // The library logs an error. The request below makes the device start again with DATA0
  if (usb_host_endpoint_halt(this->device_handle_, endpoint) != ESP_OK ||
      usb_host_endpoint_flush(this->device_handle_, endpoint) != ESP_OK ||
      usb_host_endpoint_reset_data_toggle(this->device_handle_, endpoint) != ESP_OK ||
      usb_host_endpoint_clear(this->device_handle_, endpoint) != ESP_OK)
    return false;
  // The feature number of ENDPOINT_HALT is 0
  return this->control_request_(USB_DIR_OUT | USB_TYPE_STANDARD | USB_RECIP_ENDPOINT, USB_B_REQUEST_CLEAR_FEATURE,
                                endpoint);
}

void USBStorage::reset_transport() {
  if (!this->usable_.load())
    return;
  this->reset_needed_ = false;
  bool ok = this->control_request_(USB_DIR_OUT | USB_TYPE_CLASS | USB_RECIP_INTERFACE, REQUEST_RESET, this->interface_);
  ok &= this->clear_halt(true);
  ok &= this->clear_halt(false);
  // Some devices refuse one of these and still work, so the next command shows whether it helped
  if (!ok) {
    ESP_LOGD(STORAGE_TAG, "Reset not completed");
  }
}

}  // namespace esphome::usb_host

#endif
