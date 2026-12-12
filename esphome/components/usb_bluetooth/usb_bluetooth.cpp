#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include "usb_bluetooth.h"
#include "esphome/core/log.h"
#include "usb/usb_helpers.h"

#include <cstring>

namespace esphome::usb_bluetooth {

ESPHOME_LOG_TAG(TAG, "usb_bluetooth");

static constexpr uint32_t COMMAND_TIMEOUT_ID = 0;
static constexpr uint32_t COMMAND_TIMEOUT_MS = 3000;

static constexpr uint8_t HCI_CLASS = 0xE0;
// An HCI command is a class request to the device on endpoint 0
static constexpr uint8_t HCI_COMMAND_REQUEST_TYPE =
    usb_host::USB_DIR_OUT | usb_host::USB_TYPE_CLASS | usb_host::USB_RECIP_DEVICE;
// Opcode and parameter length; the commands sent here have no parameters, those of a
// vendor setup up to 255 bytes
static constexpr size_t HCI_COMMAND_HEADER = 3;
static constexpr size_t HCI_PARAMETERS_MAX = 255;

static constexpr uint16_t OP_RESET = 0x0C03;
static constexpr uint16_t OP_READ_LOCAL_NAME = 0x0C14;
static constexpr uint16_t OP_READ_LOCAL_VERSION = 0x1001;
static constexpr uint16_t OP_READ_BD_ADDR = 0x1009;

// Bluetooth SIG assigned numbers for the HCI version
static const char *core_version(uint8_t version) {
  static constexpr const char *NAMES[] = {"1.0b", "1.1", "1.2", "2.0", "2.1", "3.0", "4.0", "4.1",
                                          "4.2",  "5.0", "5.1", "5.2", "5.3", "5.4", "6.0", "6.1"};
  return version < sizeof(NAMES) / sizeof(NAMES[0]) ? NAMES[version] : "?";
}

USBBluetooth::FindResult USBBluetooth::find_interface_() {
  const usb_config_desc_t *cfg;
  if (usb_host_get_active_config_descriptor(this->device_handle_, &cfg) != ESP_OK)
    return FindResult::FIND_RESULT_ERROR;
  this->intf_ = 0xFF;
  this->evt_ep_ = 0;
  uint8_t found = 0xFF;
  bool in_hci = false;
  int offset = 0;
  const auto *desc = reinterpret_cast<const usb_standard_desc_t *>(cfg);
  while ((desc = usb_parse_next_descriptor(desc, cfg->wTotalLength, &offset)) != nullptr) {
    if (desc->bDescriptorType == USB_W_VALUE_DT_INTERFACE) {
      const auto *intf = reinterpret_cast<const usb_intf_desc_t *>(desc);
      // With interface_description set, only the interface that matched it is taken
      in_hci =
          found == 0xFF && intf->bAlternateSetting == 0 && intf->bInterfaceClass == HCI_CLASS &&
          intf->bInterfaceSubClass == 0x01 && intf->bInterfaceProtocol == 0x01 &&
          (this->matched_interface_ == usb_host::NO_INTERFACE || intf->bInterfaceNumber == this->matched_interface_);
      if (in_hci)
        found = intf->bInterfaceNumber;
      continue;
    }
    if (desc->bDescriptorType != USB_W_VALUE_DT_ENDPOINT || !in_hci)
      continue;
    const auto *ep = reinterpret_cast<const usb_ep_desc_t *>(desc);
    if (USB_EP_DESC_GET_XFERTYPE(ep) == USB_BM_ATTRIBUTES_XFER_INT && USB_EP_DESC_GET_EP_DIR(ep)) {
      this->evt_ep_ = ep->bEndpointAddress;
      this->evt_mps_ = USB_EP_DESC_GET_MPS(ep);
    }
  }
  if (found == 0xFF)
    return FindResult::FIND_RESULT_NONE;
  if (this->evt_ep_ == 0 || this->evt_mps_ == 0 || this->evt_mps_ > usb_host::USB_MAX_PACKET_SIZE) {
    ESP_LOGE(TAG, "Bluetooth interface %u lacks a usable event endpoint", found);
    return FindResult::FIND_RESULT_ERROR;
  }
  this->intf_ = found;
  return FindResult::FIND_RESULT_FOUND;
}

void USBBluetooth::decline_() {
  const int addr = this->device_addr_;
  if (addr >= 0 && addr < 128)
    this->declined_[addr / 32] |= 1u << (addr % 32);
}

void USBBluetooth::setup() {
  usb_host::USBClient::setup();
  this->command_.reserve(HCI_COMMAND_HEADER + (this->vendor_setup_ != nullptr ? HCI_PARAMETERS_MAX : 0));
}

void USBBluetooth::on_connected() {
  const uint32_t generation = this->generation_.fetch_add(1, std::memory_order_acq_rel) + 1;
  // A device that is closed here is not opened again until it is plugged in again; on_disconnected()
  // then looks at the next device
  const FindResult found = this->find_interface_();
  if (found != FindResult::FIND_RESULT_FOUND) {
    if (found == FindResult::FIND_RESULT_ERROR) {
      ESP_LOGW(TAG, "Device %d not usable; plug it in again to retry", this->device_addr_);
    } else {
      ESP_LOGD(TAG, "No Bluetooth controller interface, closing");
    }
    this->decline_();
    this->disconnect();
    return;
  }
  const esp_err_t err = usb_host_interface_claim(this->handle_, this->device_handle_, this->intf_, 0);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Claiming interface %u failed: %s", this->intf_, esp_err_to_name(err));
    this->intf_ = 0xFF;
    this->decline_();
    this->disconnect();
    return;
  }
  ESP_LOGI(TAG, "Bluetooth controller on interface %u", this->intf_);
  this->assembler_.reset();
  this->complete_ready_.store(false, std::memory_order_release);
  this->events_stopped_.store(false, std::memory_order_release);
  // A host may send one command before the controller has said how many it takes
  this->command_allowed_.store(true, std::memory_order_release);
  this->command_queued_ = false;
  if (!this->read_event_(generation)) {
    this->finish_probe_(false);
    return;
  }
  this->step_ = ProbeStep::PROBE_STEP_RESET;
  this->send_command_(OP_RESET);
}

bool USBBluetooth::release_interface_() {
  // Stop and cancel the event read; the interface cannot be released before
  usb_host_endpoint_halt(this->device_handle_, this->evt_ep_);
  usb_host_endpoint_flush(this->device_handle_, this->evt_ep_);
  // A command still on endpoint 0 completes by itself
  if (this->commands_in_flight_.load(std::memory_order_acquire) != 0)
    return false;
  // Refused with ESP_ERR_INVALID_STATE until the callbacks of all those transfers have returned
  const esp_err_t err = usb_host_interface_release(this->handle_, this->device_handle_, this->intf_);
  if (err == ESP_ERR_INVALID_STATE)
    return false;
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Releasing interface %u failed: %s", this->intf_, esp_err_to_name(err));
  }
  return true;
}

void USBBluetooth::disconnect() {
  if (this->intf_ != 0xFF) {
    // Completions from here on see an old generation and leave the buffers alone
    if (!this->closing_) {
      this->generation_.fetch_add(1, std::memory_order_acq_rel);
      this->cancel_timeout(COMMAND_TIMEOUT_ID);
      this->pending_opcode_.store(0, std::memory_order_release);
      this->command_queued_ = false;
      this->step_ = ProbeStep::PROBE_STEP_IDLE;
      this->closing_ = true;
    }
    if (!this->release_interface_()) {
      this->enable_loop();
      return;
    }
    this->closing_ = false;
  }
  usb_host::USBClient::disconnect();
}

void USBBluetooth::on_disconnected() {
  this->complete_ready_.store(false, std::memory_order_release);
  memset(this->address_, 0, sizeof(this->address_));
  if (this->intf_ != 0xFF) {
    // Released by disconnect()
    this->intf_ = 0xFF;
    ESP_LOGI(TAG, "Bluetooth controller removed");
    // Another device may have taken a declined device's address meanwhile: look at all again
    memset(this->declined_, 0, sizeof(this->declined_));
  } else {
    // Not a Bluetooth dongle, or refused by the vid/pid filter: not opened again while plugged in
    this->decline_();
  }
  // The host library announces a device once, so one plugged in while this client was busy with
  // another device (claimed or not) was never offered to it. Deferred: the device is still open here.
  this->defer([this]() { this->try_next_device_(); });
  usb_host::USBClient::on_disconnected();
}

// USB task. One read is one wMaxPacketSize packet; events are put back together by their own length
// field, because an event that is a whole number of packets long ends without a short packet.
bool USBBluetooth::read_event_(uint32_t generation) {
  const bool submitted = this->transfer_in(
      this->evt_ep_,
      [this, generation](const usb_host::TransferStatus &status) {
        if (generation != this->generation_.load(std::memory_order_acquire))
          return;
        if (!status.success) {
          // A removed or closed device is handled by the disconnect
          if (status.error_code != USB_TRANSFER_STATUS_NO_DEVICE && status.error_code != USB_TRANSFER_STATUS_CANCELED) {
            ESP_LOGW(TAG, "Event endpoint stopped (status %u)", status.error_code);
            this->events_stopped_.store(true, std::memory_order_release);
            this->enable_loop_soon_any_context();
          }
          return;
        }
        switch (this->assembler_.add(status.data, status.data_len, this->evt_mps_)) {
          case HciEventAssembler::Result::RESULT_COMPLETE: {
            // Stored before the answer is handed over, so the main loop sees it with the answer
            uint8_t credits;
            if (parse_command_credits(this->assembler_.data(), this->assembler_.size(), credits)) {
              this->command_allowed_.store(credits != 0, std::memory_order_release);
              if (credits != 0)
                this->enable_loop_soon_any_context();
            }
            HciCommandAnswer answer;
            if (!this->complete_ready_.load(std::memory_order_acquire) &&
                parse_command_answer(this->assembler_.data(), this->assembler_.size(),
                                     this->pending_opcode_.load(std::memory_order_acquire), answer)) {
              memcpy(this->complete_, this->assembler_.data(), this->assembler_.size());
              this->complete_len_ = this->assembler_.size();
              this->complete_ready_.store(true, std::memory_order_release);
              this->enable_loop_soon_any_context();
            }
            break;
          }
          case HciEventAssembler::Result::RESULT_BROKEN:
            ESP_LOGW(TAG, "Dropped an incomplete HCI event (%u bytes)", static_cast<unsigned>(this->assembler_.size()));
            break;
          case HciEventAssembler::Result::RESULT_INCOMPLETE:
            break;
        }
        if (!this->read_event_(generation)) {
          this->events_stopped_.store(true, std::memory_order_release);
          this->enable_loop_soon_any_context();
        }
      },
      this->evt_mps_);
  if (!submitted) {
    ESP_LOGE(TAG, "Event read not submitted");
  }
  return submitted;
}

void USBBluetooth::try_next_device_() {
  // Busy with another device: the scan runs again when that one is closed
  if (this->state_ != usb_host::USB_CLIENT_INIT) {
    ESP_LOGD(TAG, "Busy, looking at other devices later");
    return;
  }
  uint8_t addrs[32];
  int count = 0;
  const esp_err_t err = usb_host_device_addr_list_fill(sizeof(addrs), addrs, &count);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Listing devices failed: %s", esp_err_to_name(err));
    return;
  }
  // Addresses are reused: forget declined devices that are gone
  uint32_t present[4]{};
  for (int i = 0; i < count; i++) {
    if (addrs[i] < 128)
      present[addrs[i] / 32] |= 1u << (addrs[i] % 32);
  }
  for (size_t i = 0; i < 4; i++)
    this->declined_[i] &= present[i];
  for (int i = 0; i < count; i++) {
    const uint8_t addr = addrs[i];
    if (addr < 128 && (this->declined_[addr / 32] & (1u << (addr % 32))) == 0) {
      // Each device is looked at once, also when the vid/pid filter refuses it
      this->declined_[addr / 32] |= 1u << (addr % 32);
      this->on_opened(addr);
      this->enable_loop();
      return;
    }
  }
}

void USBBluetooth::send_command_(uint16_t opcode, const uint8_t *params, size_t len) {
  // Reserved in setup(): assign() and insert() reuse the buffer. The parameters are copied, so a queued
  // command does not point into the caller's buffer
  this->command_.assign(
      {static_cast<uint8_t>(opcode & 0xFF), static_cast<uint8_t>(opcode >> 8), static_cast<uint8_t>(len)});
  this->command_.insert(this->command_.end(), params, params + len);
  this->submit_command_();
}

void USBBluetooth::submit_command_() {
  const uint16_t opcode = encode_uint16(this->command_[1], this->command_[0]);
  this->command_queued_ = !this->command_submittable_();
  if (this->command_queued_) {
    // loop() submits it when an event allows a command again and the last control transfer has completed
    this->set_timeout(COMMAND_TIMEOUT_ID, COMMAND_TIMEOUT_MS, [this]() {
      ESP_LOGE(TAG, "Controller does not take HCI command 0x%04X", encode_uint16(this->command_[1], this->command_[0]));
      this->finish_probe_(false);
    });
    return;
  }
  this->pending_opcode_.store(opcode, std::memory_order_release);
  // Counted before the submit: the completion can run before it returns
  this->commands_in_flight_.fetch_add(1, std::memory_order_acq_rel);
  // A device-recipient class request: wIndex is 0 (Bluetooth Core, USB transport)
  const bool sent = this->control_transfer(
      HCI_COMMAND_REQUEST_TYPE, 0, 0, 0,
      [this, opcode](const usb_host::TransferStatus &status) {
        if (!status.success) {
          ESP_LOGW(TAG, "HCI command 0x%04X not taken (status %u)", opcode, status.error_code);
        }
        this->commands_in_flight_.fetch_sub(1, std::memory_order_acq_rel);
        // A command queued behind this transfer can go now
        this->enable_loop_soon_any_context();
      },
      this->command_);
  if (!sent) {
    this->commands_in_flight_.fetch_sub(1, std::memory_order_acq_rel);
    ESP_LOGE(TAG, "HCI command 0x%04X not submitted", opcode);
    this->finish_probe_(false);
    return;
  }
  this->set_timeout(COMMAND_TIMEOUT_ID, COMMAND_TIMEOUT_MS, [this]() {
    ESP_LOGE(TAG, "No answer to HCI command 0x%04X", this->pending_opcode_.load(std::memory_order_acquire));
    this->finish_probe_(false);
  });
}

void USBBluetooth::loop() {
  bool work = this->process_usb_events_();
  if (this->closing_) {
    this->disconnect();
    return;
  }
  // A device that could not be opened is left with its address set and is not announced again:
  // skip it and look at the other ones
  if (this->state_ == usb_host::USB_CLIENT_INIT && this->device_addr_ >= 0) {
    this->decline_();
    this->device_addr_ = -1;
    this->try_next_device_();
    work = true;
  }
  // After process_usb_events_(): a stop caused by removing the dongle is then already a disconnect
  if (this->events_stopped_.exchange(false, std::memory_order_acq_rel) && this->intf_ != 0xFF &&
      this->step_ != ProbeStep::PROBE_STEP_FAILED) {
    ESP_LOGE(TAG, "No more HCI events from the controller; plug it in again");
    this->finish_probe_(false);
  }
  if (this->complete_ready_.load(std::memory_order_acquire)) {
    work = true;
    this->cancel_timeout(COMMAND_TIMEOUT_ID);
    // Zero after a timeout: the late answer is then ignored
    const uint16_t opcode = this->pending_opcode_.exchange(0, std::memory_order_acq_rel);
    // Copy out before the flag lets the USB task write the buffer again
    uint8_t event[HCI_EVENT_MAX];
    const size_t len = this->complete_len_;
    memcpy(event, this->complete_, len);
    this->complete_ready_.store(false, std::memory_order_release);
    HciCommandAnswer answer;
    if (parse_command_answer(event, len, opcode, answer)) {
      if (answer.status == 0) {
        this->handle_command_complete_(answer.params, answer.params_len);
      } else if (this->step_ == ProbeStep::PROBE_STEP_READ_NAME) {
        // Read Local Name is a BR/EDR command: an LE-only controller may refuse it and still work
        ESP_LOGI(TAG, "Controller ready: Bluetooth %s, manufacturer %u, no name", core_version(this->hci_version_),
                 this->manufacturer_);
        this->finish_probe_(true);
      } else {
        ESP_LOGE(TAG, "HCI command 0x%04X failed, status 0x%02X", opcode, answer.status);
        this->finish_probe_(false);
      }
    }
  }
  if (this->command_queued_ && this->command_submittable_()) {
    work = true;
    this->submit_command_();
  }
  if (!work)
    this->disable_loop();
}

bool USBBluetooth::check_length_(size_t len, size_t needed) {
  if (len >= needed)
    return true;
  // command_ still holds the command that was answered
  ESP_LOGE(TAG, "Answer to HCI command 0x%04X too short: %u bytes, expected %u",
           encode_uint16(this->command_[1], this->command_[0]), static_cast<unsigned>(len),
           static_cast<unsigned>(needed));
  this->finish_probe_(false);
  return false;
}

void USBBluetooth::handle_command_complete_(const uint8_t *ret, size_t len) {
  switch (this->step_) {
    case ProbeStep::PROBE_STEP_RESET:
      this->step_ = ProbeStep::PROBE_STEP_READ_VERSION;
      this->send_command_(OP_READ_LOCAL_VERSION);
      return;

    case ProbeStep::PROBE_STEP_READ_VERSION:
    case ProbeStep::PROBE_STEP_READ_VERSION_AFTER_SETUP: {
      HciVersion version;
      if (!parse_local_version(ret, len, version)) {
        this->check_length_(len, HCI_VERSION_LENGTH);
        return;
      }
      this->hci_version_ = version.hci_version;
      this->manufacturer_ = version.manufacturer;
      this->hci_revision_ = version.hci_revision;
      this->lmp_subversion_ = version.lmp_subversion;
      ESP_LOGD(TAG, "HCI revision 0x%04X, LMP subversion 0x%04X", version.hci_revision, version.lmp_subversion);
      if (this->step_ == ProbeStep::PROBE_STEP_READ_VERSION_AFTER_SETUP) {
        this->vendor_setup_->on_version_changed(version);
      } else if (this->vendor_setup_ != nullptr) {
        // Set before the call: a command that cannot be sent leaves the probe failed
        this->step_ = ProbeStep::PROBE_STEP_VENDOR_SETUP;
        this->handle_vendor_result_(this->vendor_setup_->start(*this, version));
        return;
      } else if (version.manufacturer == HCI_MANUFACTURER_REALTEK) {
        ESP_LOGW(TAG,
                 "Realtek controller (HCI revision 0x%04X, LMP subversion 0x%04X) without 'realtek:' firmware: on its "
                 "ROM it does not work on the air",
                 version.hci_revision, version.lmp_subversion);
      }
      this->read_address_();
      return;
    }

    case ProbeStep::PROBE_STEP_VENDOR_SETUP:
      this->handle_vendor_result_(this->vendor_setup_->on_command_complete(*this, ret, len));
      return;

    case ProbeStep::PROBE_STEP_READ_ADDRESS:
      if (!this->check_length_(len, 6))
        return;
      for (size_t i = 0; i < 6; i++)
        this->address_[i] = ret[5 - i];
      this->step_ = ProbeStep::PROBE_STEP_READ_NAME;
      this->send_command_(OP_READ_LOCAL_NAME);
      return;

    case ProbeStep::PROBE_STEP_READ_NAME: {
      // The name is NUL terminated, but some controllers pad it with 0xFF instead
      size_t name_len = 0;
      while (name_len < len && ret[name_len] != 0x00 && ret[name_len] != 0xFF)
        name_len++;
      ESP_LOGI(TAG,
               "Controller ready: Bluetooth %s, manufacturer %u, address %02X:%02X:%02X:%02X:%02X:%02X, name '%.*s'",
               core_version(this->hci_version_), this->manufacturer_, this->address_[0], this->address_[1],
               this->address_[2], this->address_[3], this->address_[4], this->address_[5], static_cast<int>(name_len),
               reinterpret_cast<const char *>(ret));
      this->finish_probe_(true);
      return;
    }

    case ProbeStep::PROBE_STEP_IDLE:
    case ProbeStep::PROBE_STEP_READY:
    case ProbeStep::PROBE_STEP_FAILED:
      return;
  }
}

void USBBluetooth::handle_vendor_result_(VendorSetup::Result result) {
  switch (result) {
    case VendorSetup::Result::RESULT_PENDING:
      return;
    case VendorSetup::Result::RESULT_DONE:
      this->step_ = ProbeStep::PROBE_STEP_READ_VERSION_AFTER_SETUP;
      this->send_command_(OP_READ_LOCAL_VERSION);
      return;
    case VendorSetup::Result::RESULT_SKIPPED:
      this->read_address_();
      return;
    case VendorSetup::Result::RESULT_FAILED:
      this->finish_probe_(false);
      return;
  }
}

void USBBluetooth::read_address_() {
  this->step_ = ProbeStep::PROBE_STEP_READ_ADDRESS;
  this->send_command_(OP_READ_BD_ADDR);
}

void USBBluetooth::finish_probe_(bool ok) {
  this->cancel_timeout(COMMAND_TIMEOUT_ID);
  this->pending_opcode_.store(0, std::memory_order_release);
  this->command_queued_ = false;
  this->step_ = ok ? ProbeStep::PROBE_STEP_READY : ProbeStep::PROBE_STEP_FAILED;
  if (ok) {
    this->status_clear_warning();
  } else {
    this->status_set_warning(LOG_STR("Bluetooth controller did not start"));
  }
  // Presence and controller readiness are reported separately.
  this->report_connected_();
  // Which dongle this is, also when it did not start; readable from here on
  usb_host::UsbDeviceInfo info;
  if (this->get_device_info(info)) {
    ESP_LOGI(TAG, "Dongle %04X:%04X, manufacturer '%s', product '%s'", info.vendor_id, info.product_id,
             info.manufacturer, info.product);
  }
}

void USBBluetooth::dump_config() {
  usb_host::USBClient::dump_config();
  ESP_LOGCONFIG(TAG, "USB Bluetooth:");
  if (this->vendor_setup_ != nullptr)
    this->vendor_setup_->dump_config();
  usb_host::UsbDeviceInfo info;
  if (!this->get_device_info(info)) {
    ESP_LOGCONFIG(TAG, "  Dongle: none, or still starting");
    return;
  }
  ESP_LOGCONFIG(TAG,
                "  Dongle: %04X:%04X\n"
                "  Manufacturer: %s\n"
                "  Product: %s",
                info.vendor_id, info.product_id, info.manufacturer, info.product);
  if (!this->is_controller_ready()) {
    ESP_LOGCONFIG(TAG, "  Controller: not ready");
    return;
  }
  ESP_LOGCONFIG(TAG,
                "  Controller: Bluetooth %s, manufacturer %u\n"
                "  HCI revision: 0x%04X, LMP subversion: 0x%04X\n"
                "  Address: %02X:%02X:%02X:%02X:%02X:%02X",
                core_version(this->hci_version_), this->manufacturer_, this->hci_revision_, this->lmp_subversion_,
                this->address_[0], this->address_[1], this->address_[2], this->address_[3], this->address_[4],
                this->address_[5]);
}

}  // namespace esphome::usb_bluetooth

#endif
