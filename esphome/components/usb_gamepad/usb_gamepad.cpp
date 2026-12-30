#include "usb_gamepad.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include <algorithm>
#include <cstring>
#include <vector>

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "ds4_protocol.h"
#include "usb/usb_helpers.h"
#include "xbox_protocol.h"

namespace esphome::usb_gamepad {

ESPHOME_LOG_TAG(TAG, "usb_gamepad");

static constexpr UBaseType_t REPORT_QUEUE_SIZE = 16;
static constexpr uint32_t RESTART_READ_ID = 0;
static constexpr uint32_t FIRST_RESTART_READ_MS = 10;
static constexpr uint32_t RESTART_READ_MS = 500;

// Interface class, subclass and protocol of the controls
static constexpr uint8_t CLASS_VENDOR = 0xFF;
static constexpr uint8_t SUBCLASS_XBOX_360 = 0x5D;
static constexpr uint8_t PROTOCOL_XBOX_360 = 0x01;
static constexpr uint8_t SUBCLASS_XBOX_ONE = 0x47;
static constexpr uint8_t PROTOCOL_XBOX_ONE = 0xD0;

// The DualShock 4 is a HID device like any other, so only its ids tell what it is
static constexpr uint16_t VID_SONY = 0x054C;
static constexpr uint16_t PID_DUALSHOCK_4 = 0x05C4;
static constexpr uint16_t PID_DUALSHOCK_4_V2 = 0x09CC;
static constexpr uint8_t DESCRIPTOR_TYPE_HID = 0x21;
static constexpr uint8_t DESCRIPTOR_TYPE_HID_REPORT = 0x22;
/// Offset of wDescriptorLength, the size of the report descriptor, in the HID descriptor
static constexpr uint8_t HID_REPORT_LENGTH_OFFSET = 7;
/// Room for the report descriptor, 507 bytes on an original controller, in whole packets
static constexpr size_t REPORT_DESCRIPTOR_SIZE = 512;

// GIP, the protocol of the Xbox One and later
static constexpr uint8_t GIP_ACKNOWLEDGE = 0x01;
static constexpr uint8_t GIP_POWER = 0x05;
static constexpr uint8_t GIP_AUTHENTICATE = 0x06;
static constexpr uint8_t GIP_VIRTUAL_KEY = 0x07;
static constexpr uint8_t GIP_LED = 0x0A;
static constexpr uint16_t VID_MICROSOFT = 0x045E;
static constexpr uint16_t PID_XBOX_ONE_S = 0x02EA;
static constexpr uint16_t PID_XBOX_ELITE_2 = 0x0B00;
static constexpr uint8_t GIP_OPTION_ACKNOWLEDGE = 0x10;
static constexpr uint8_t GIP_OPTION_INTERNAL = 0x20;

static const LogString *type_name(ControllerType type) {
  switch (type) {
    case ControllerType::CONTROLLER_TYPE_XBOX_360:
      return LOG_STR("Xbox 360");
    case ControllerType::CONTROLLER_TYPE_XBOX_ONE:
      return LOG_STR("Xbox One or Series");
    case ControllerType::CONTROLLER_TYPE_DUALSHOCK_4:
      return LOG_STR("DualShock 4");
    default:
      return LOG_STR("none");
  }
}

void USBGamepad::setup() {
  this->reports_ = xQueueCreate(REPORT_QUEUE_SIZE, sizeof(Report));
  if (this->reports_ == nullptr) {
    this->mark_failed(LOG_STR("Failed to create the report queue"));
    return;
  }
  if (usb_host_transfer_alloc(usb_host::SETUP_PACKET_SIZE + REPORT_DESCRIPTOR_SIZE, 0, &this->descriptor_transfer_) !=
      ESP_OK) {
    this->mark_failed(LOG_STR("Failed to allocate the descriptor transfer"));
    return;
  }
  USBClient::setup();
}

void USBGamepad::dump_config() {
  USBClient::dump_config();
  ESP_LOGCONFIG(TAG, "  Controller: %s", LOG_STR_ARG(type_name(this->type_)));
}

void USBGamepad::loop() {
  const bool had_usb_event = this->process_usb_events_();
  Report report;
  while (xQueueReceive(this->reports_, &report, 0) == pdTRUE)
    this->handle_report_(report);
  this->update_axes_(this->gamepad_state_.axes);
  if (this->read_failed_.exchange(false)) {
    // Also seen while the controller is being unplugged; the disconnect cancels this
    this->set_timeout(RESTART_READ_ID, this->failed_reads_ == 0 ? FIRST_RESTART_READ_MS : RESTART_READ_MS,
                      [this]() { this->restart_read_(); });
  }
  if (this->halt_cleared_.exchange(false))
    this->claim_again_();
  // An error halts the endpoint on this side, which then refuses every transfer
  if (this->send_failed_.exchange(false) && this->reading_.load()) {
    this->stop_endpoint_(this->out_endpoint_);
    usb_host_endpoint_clear(this->device_handle_, this->out_endpoint_);
  }
  if (!had_usb_event)
    this->disable_loop();
}

bool USBGamepad::find_interface_() {
  const usb_config_desc_t *config;
  if (usb_host_get_active_config_descriptor(this->device_handle_, &config) != ESP_OK)
    return false;
  const usb_device_desc_t *device;
  if (usb_host_get_device_descriptor(this->device_handle_, &device) != ESP_OK)
    return false;
  const bool is_ds4 =
      device->idVendor == VID_SONY && (device->idProduct == PID_DUALSHOCK_4 || device->idProduct == PID_DUALSHOCK_4_V2);
  int offset = 0;
  const auto *descriptor = reinterpret_cast<const usb_standard_desc_t *>(config);
  while ((descriptor = usb_parse_next_descriptor_of_type(descriptor, config->wTotalLength,
                                                         USB_B_DESCRIPTOR_TYPE_INTERFACE, &offset)) != nullptr) {
    const auto *interface = reinterpret_cast<const usb_intf_desc_t *>(descriptor);
    if (interface->bAlternateSetting != 0)
      continue;
    ControllerType type;
    if (is_ds4 && interface->bInterfaceClass == USB_CLASS_HID) {
      type = ControllerType::CONTROLLER_TYPE_DUALSHOCK_4;
    } else if (interface->bInterfaceClass != CLASS_VENDOR) {
      continue;
    } else if (interface->bInterfaceSubClass == SUBCLASS_XBOX_360 &&
               interface->bInterfaceProtocol == PROTOCOL_XBOX_360) {
      type = ControllerType::CONTROLLER_TYPE_XBOX_360;
    } else if (interface->bInterfaceSubClass == SUBCLASS_XBOX_ONE &&
               interface->bInterfaceProtocol == PROTOCOL_XBOX_ONE && interface->bInterfaceNumber == 0) {
      // The other interfaces of this kind carry sound
      type = ControllerType::CONTROLLER_TYPE_XBOX_ONE;
    } else {
      continue;
    }
    this->in_endpoint_ = 0;
    this->out_endpoint_ = 0;
    for (int i = 0; i < interface->bNumEndpoints; i++) {
      int endpoint_offset = offset;
      const auto *endpoint =
          usb_parse_endpoint_descriptor_by_index(interface, i, config->wTotalLength, &endpoint_offset);
      if (endpoint == nullptr || USB_EP_DESC_GET_XFERTYPE(endpoint) != USB_TRANSFER_TYPE_INTR)
        continue;
      if (USB_EP_DESC_GET_EP_DIR(endpoint) != 0) {
        this->in_endpoint_ = endpoint->bEndpointAddress;
        this->in_packet_size_ = std::min<size_t>(USB_EP_DESC_GET_MPS(endpoint), REPORT_SIZE);
      } else {
        this->out_endpoint_ = endpoint->bEndpointAddress;
      }
    }
    if (this->in_endpoint_ == 0 || this->out_endpoint_ == 0)
      continue;
    if (type == ControllerType::CONTROLLER_TYPE_DUALSHOCK_4) {
      int hid_offset = offset;
      const auto *hid =
          usb_parse_next_descriptor_of_type(descriptor, config->wTotalLength, DESCRIPTOR_TYPE_HID, &hid_offset);
      if (hid == nullptr || hid->bLength < HID_REPORT_LENGTH_OFFSET + 2)
        continue;
      const auto *length = reinterpret_cast<const uint8_t *>(hid) + HID_REPORT_LENGTH_OFFSET;
      this->report_descriptor_size_ = encode_uint16(length[1], length[0]);
    }
    this->interface_number_ = interface->bInterfaceNumber;
    this->type_ = type;
    return true;
  }
  return false;
}

void USBGamepad::on_connected() {
  if (!this->find_interface_()) {
    ESP_LOGD(TAG, "Not a supported game controller");
    this->disconnect();
    return;
  }
  esp_err_t err = usb_host_interface_claim(this->handle_, this->device_handle_, this->interface_number_, 0);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Claiming the interface failed: %s", esp_err_to_name(err));
    this->type_ = ControllerType::CONTROLLER_TYPE_NONE;
    this->disconnect();
    return;
  }
  ESP_LOGI(TAG, "%s controller connected", LOG_STR_ARG(type_name(this->type_)));
  this->read_failed_.store(false);
  this->halt_cleared_.store(false);
  this->send_failed_.store(false);
  this->claimed_ = true;
  this->failed_reads_ = 0;
  this->reading_.store(true);
  this->read_();
  this->start_controller_();
}

void USBGamepad::on_disconnected() {
  this->cancel_timeout(RESTART_READ_ID);
  this->reading_.store(false);
  if (this->type_ != ControllerType::CONTROLLER_TYPE_NONE) {
    if (this->claimed_) {
      this->stop_endpoint_(this->in_endpoint_);
      this->stop_endpoint_(this->out_endpoint_);
      usb_host_interface_release(this->handle_, this->device_handle_, this->interface_number_);
      this->claimed_ = false;
    }
    ESP_LOGI(TAG, "%s controller disconnected", LOG_STR_ARG(type_name(this->type_)));
    this->type_ = ControllerType::CONTROLLER_TYPE_NONE;
    xQueueReset(this->reports_);
    this->release_controls_();
    this->status_clear_warning();
  }
  USBClient::on_disconnected();
}

void USBGamepad::start_controller_() {
  if (this->type_ == ControllerType::CONTROLLER_TYPE_DUALSHOCK_4) {
    this->read_report_descriptor_();
    return;
  }
  if (this->type_ == ControllerType::CONTROLLER_TYPE_XBOX_360) {
    // Some controllers of other makers finish starting up only after this request; the answer has no use
    const auto done = [](const usb_host::TransferStatus &status) {
      ESP_LOGD(TAG, "Start request: status %u, %u bytes", status.error_code, static_cast<unsigned>(status.data_len));
    };
    this->control_transfer(
        USB_BM_REQUEST_TYPE_DIR_IN | USB_BM_REQUEST_TYPE_TYPE_VENDOR | USB_BM_REQUEST_TYPE_RECIP_INTERFACE, 0x01,
        0x0100, 0, done, std::vector<uint8_t>(20));
    // Light the first quarter of the ring; it blinks until it is set
    this->send_({0x01, 0x03, 0x06});
    return;
  }
  // The controller sends no reports before these
  this->sequence_ = 0;
  this->send_gip_({GIP_POWER, GIP_OPTION_INTERNAL, 0, 0x01, 0x00});
  const usb_device_desc_t *device;
  if (usb_host_get_device_descriptor(this->device_handle_, &device) == ESP_OK && device->idVendor == VID_MICROSOFT &&
      (device->idProduct == PID_XBOX_ONE_S || device->idProduct == PID_XBOX_ELITE_2)) {
    // As in xpad: needed by a controller that was used over Bluetooth before
    this->send_gip_({GIP_POWER, GIP_OPTION_INTERNAL, 0, 0x0F, 0x06});
  }
  this->send_gip_({GIP_LED, GIP_OPTION_INTERNAL, 0, 0x03, 0x00, 0x01, 0x14});
  this->send_gip_({GIP_AUTHENTICATE, GIP_OPTION_INTERNAL, 0, 0x02, 0x01, 0x00});
}

/// Some copies of the DualShock 4 send no reports until the host has read this; its content has no use.
void USBGamepad::read_report_descriptor_() {
  const usb_device_desc_t *device;
  esp_err_t err = usb_host_get_device_descriptor(this->device_handle_, &device);
  if (err == ESP_OK) {
    const uint16_t length = std::min<size_t>(this->report_descriptor_size_, REPORT_DESCRIPTOR_SIZE);
    usb_transfer_t *transfer = this->descriptor_transfer_;
    auto *setup = reinterpret_cast<usb_setup_packet_t *>(transfer->data_buffer);
    setup->bmRequestType =
        USB_BM_REQUEST_TYPE_DIR_IN | USB_BM_REQUEST_TYPE_TYPE_STANDARD | USB_BM_REQUEST_TYPE_RECIP_INTERFACE;
    setup->bRequest = USB_B_REQUEST_GET_DESCRIPTOR;
    setup->wValue = DESCRIPTOR_TYPE_HID_REPORT << 8;
    setup->wIndex = this->interface_number_;
    setup->wLength = length;
    // A read that is not a whole number of packets never finishes
    transfer->num_bytes = usb_host::SETUP_PACKET_SIZE + usb_round_up_to_mps(length, device->bMaxPacketSize0);
    transfer->device_handle = this->device_handle_;
    transfer->bEndpointAddress = 0;
    transfer->callback = [](usb_transfer_t *result) {
      if (result->status != USB_TRANSFER_STATUS_COMPLETED && result->status != USB_TRANSFER_STATUS_NO_DEVICE) {
        ESP_LOGW(TAG, "Reading the report descriptor failed, status %d", result->status);
      }
    };
    err = usb_host_transfer_submit_control(this->handle_, transfer);
  }
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Reading the report descriptor failed: %s", esp_err_to_name(err));
  }
}

void USBGamepad::send_(const uint8_t *packet, size_t length) {
  const auto done = [this](const usb_host::TransferStatus &status) {
    if (status.success || !this->reading_.load())
      return;
    ESP_LOGD(TAG, "Sending to the controller failed, status %u", status.error_code);
    this->send_failed_.store(true);
    this->enable_loop_soon_any_context();
  };
  this->transfer_out(this->out_endpoint_, done, packet, length);
}

void USBGamepad::send_gip_(std::initializer_list<uint8_t> packet) {
  std::array<uint8_t, 8> data{};
  std::copy(packet.begin(), packet.end(), data.begin());
  data[2] = this->sequence_++;
  this->send_(data.data(), packet.size());
}

void USBGamepad::stop_endpoint_(uint8_t endpoint) {
  usb_host_endpoint_halt(this->device_handle_, endpoint);
  usb_host_endpoint_flush(this->device_handle_, endpoint);
}

// Main loop and USB task
void USBGamepad::read_() {
  const auto done = [this](const usb_host::TransferStatus &status) {
    if (!this->reading_.load())
      return;
    if (!status.success) {
      this->read_status_.store(status.error_code);
      this->read_failed_.store(true);
      this->enable_loop_soon_any_context();
      return;
    }
    Report report;
    report.length = std::min<size_t>(status.data_len, REPORT_SIZE);
    std::memcpy(report.data.data(), status.data, report.length);
    // Without room the oldest report goes, since the last one says what is pressed now
    if (xQueueSend(this->reports_, &report, 0) != pdTRUE) {
      Report oldest;
      xQueueReceive(this->reports_, &oldest, 0);
      xQueueSend(this->reports_, &report, 0);
    }
    this->enable_loop_soon_any_context();
    this->read_();
  };
  if (!this->transfer_in(this->in_endpoint_, done, this->in_packet_size_)) {
    this->read_failed_.store(true);
    this->enable_loop_soon_any_context();
  }
}

// The first time only this side starts again; after that the endpoints of the controller and the host channels too
void USBGamepad::restart_read_() {
  if (!this->reading_.load())
    return;
  const uint8_t attempt = this->failed_reads_;
  if (attempt < UINT8_MAX)
    this->failed_reads_++;
  if (this->read_error_log_.allow(App.get_loop_component_start_time())) {
    ESP_LOGW(TAG, "Reading failed with status %u, trying again", this->read_status_.load());
  }
  if (this->claimed_)
    this->stop_endpoint_(this->in_endpoint_);
  if (attempt == 0) {
    usb_host_endpoint_clear(this->device_handle_, this->in_endpoint_);
    this->read_();
    return;
  }
  // A held button or stick must not stay on while nothing is known about it
  this->release_controls_();
  this->status_set_warning(LOG_STR("no reports from the controller"));
  const auto clear_halt = [this](uint8_t endpoint, const usb_host::transfer_cb_t &callback) {
    return this->control_transfer(USB_BM_REQUEST_TYPE_RECIP_ENDPOINT, USB_B_REQUEST_CLEAR_FEATURE, ENDPOINT_HALT,
                                  endpoint, callback);
  };
  const auto done = [this](const usb_host::TransferStatus &status) {
    if (status.success) {
      this->halt_cleared_.store(true);
    } else {
      ESP_LOGD(TAG, "Clearing the endpoint failed, status %u", status.error_code);
      this->read_failed_.store(true);
    }
    this->enable_loop_soon_any_context();
  };
  // The result of the first is not needed; the second waits for it
  clear_halt(this->out_endpoint_, [](const usb_host::TransferStatus &) {});
  if (!clear_halt(this->in_endpoint_, done)) {
    this->read_failed_.store(true);
    this->enable_loop_soon_any_context();
  }
}

/// Takes new host channels, whose data toggles match the endpoints that were just cleared.
void USBGamepad::claim_again_() {
  if (!this->reading_.load())
    return;
  esp_err_t err = ESP_OK;
  if (this->claimed_) {
    this->stop_endpoint_(this->out_endpoint_);
    err = usb_host_interface_release(this->handle_, this->device_handle_, this->interface_number_);
    this->claimed_ = err != ESP_OK;
  }
  if (!this->claimed_) {
    err = usb_host_interface_claim(this->handle_, this->device_handle_, this->interface_number_, 0);
    this->claimed_ = err == ESP_OK;
  }
  if (err != ESP_OK) {
    ESP_LOGD(TAG, "Claiming the interface again failed: %s", esp_err_to_name(err));
    this->read_failed_.store(true);
    this->enable_loop_soon_any_context();
    return;
  }
  ESP_LOGD(TAG, "Reading again, attempt %u", this->failed_reads_);
  this->read_();
}

void USBGamepad::release_controls_() {
  this->update_buttons_(0);
  this->gamepad_state_ = {};
  this->update_axes_(this->gamepad_state_.axes);
}

static bool parse_report(ControllerType type, const uint8_t *data, size_t length, GamepadState &state) {
  switch (type) {
    case ControllerType::CONTROLLER_TYPE_XBOX_360:
      return parse_xbox_360(data, length, state);
    case ControllerType::CONTROLLER_TYPE_XBOX_ONE:
      return parse_xbox_one(data, length, state);
    case ControllerType::CONTROLLER_TYPE_DUALSHOCK_4:
      return parse_ds4(data, length, state);
    default:
      return false;
  }
}

void USBGamepad::handle_report_(const Report &report) {
  // Queued by a transfer that finished during the disconnect
  if (this->type_ == ControllerType::CONTROLLER_TYPE_NONE)
    return;
  if (this->failed_reads_ != 0) {
    ESP_LOGI(TAG, "Reading works again after attempt %u", this->failed_reads_);
    this->failed_reads_ = 0;
    this->status_clear_warning();
  }
  const uint8_t *data = report.data.data();
  // The controller repeats the report of the Xbox button until it is acknowledged
  if (this->type_ == ControllerType::CONTROLLER_TYPE_XBOX_ONE && report.length >= 4 && data[0] == GIP_VIRTUAL_KEY &&
      data[1] == (GIP_OPTION_ACKNOWLEDGE | GIP_OPTION_INTERNAL)) {
    this->send_({GIP_ACKNOWLEDGE, GIP_OPTION_INTERNAL, data[2], 0x09, 0x00, GIP_VIRTUAL_KEY, GIP_OPTION_INTERNAL, 0x02,
                 0x00, 0x00, 0x00, 0x00, 0x00});
  }
  GamepadState state = this->gamepad_state_;
  if (!parse_report(this->type_, data, report.length, state)) {
    char hex[format_hex_pretty_size(REPORT_SIZE)];
    ESP_LOGV(TAG, "Other report: %s", format_hex_pretty_to(hex, data, report.length));
    return;
  }
  this->gamepad_state_.axes = state.axes;
  this->update_buttons_(state.buttons);
}

void USBGamepad::update_buttons_(uint16_t buttons) {
  const uint16_t changed = this->gamepad_state_.buttons ^ buttons;
  this->gamepad_state_.buttons = buttons;
  for (uint8_t i = 0; i < BUTTON_COUNT; i++) {
    if ((changed & (1U << i)) == 0)
      continue;
    [[maybe_unused]] const auto button = static_cast<Button>(i);
    if ((buttons & (1U << i)) != 0) {
      ESP_LOGV(TAG, "Button %u pressed", i);
#ifdef USB_GAMEPAD_ON_BUTTON_PRESS_COUNT
      this->button_press_.trigger(button);
#endif
    } else {
      ESP_LOGV(TAG, "Button %u released", i);
#ifdef USB_GAMEPAD_ON_BUTTON_RELEASE_COUNT
      this->button_release_.trigger(button);
#endif
    }
  }
}

void USBGamepad::update_axes_([[maybe_unused]] const std::array<int16_t, AXIS_COUNT> &axes) {
#ifdef USB_GAMEPAD_ON_AXIS_COUNT
  for (uint8_t i = 0; i < AXIS_COUNT; i++) {
    if (axes[i] == this->reported_axes_[i])
      continue;
    this->reported_axes_[i] = axes[i];
    this->axis_.trigger(static_cast<Axis>(i), axes[i]);
  }
#endif
}

}  // namespace esphome::usb_gamepad

#endif
