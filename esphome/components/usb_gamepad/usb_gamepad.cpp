#include "usb_gamepad.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include <algorithm>
#include <cinttypes>
#include <cstring>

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
static constexpr uint32_t START_ID = 1;
static constexpr uint32_t FIRST_RESTART_READ_MS = 10;
static constexpr uint32_t RESTART_READ_MS = 500;
// A failed start step is tried again after 100 ms, then after twice as long each time, up to 6.4 s
static constexpr uint32_t START_RETRY_MS = 100;
static constexpr uint8_t MAX_START_RETRY_SHIFT = 6;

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
  if (!this->allocate_(this->read_transfer_, REPORT_SIZE) || !this->allocate_(this->send_transfer_, REPORT_SIZE) ||
      !this->allocate_(this->control_transfer_, usb_host::SETUP_PACKET_SIZE + REPORT_DESCRIPTOR_SIZE)) {
    this->mark_failed(LOG_STR("Failed to allocate the transfers"));
    return;
  }
  USBClient::setup();
}

bool USBGamepad::allocate_(Transfer &transfer, size_t size) {
  if (usb_host_transfer_alloc(size, 0, &transfer.transfer) != ESP_OK)
    return false;
  transfer.transfer->context = this;
  transfer.transfer->callback = transfer_done;
  return true;
}

void USBGamepad::dump_config() {
  USBClient::dump_config();
  ESP_LOGCONFIG(TAG, "  Controller: %s", LOG_STR_ARG(type_name(this->type_)));
}

void USBGamepad::loop() {
  const bool had_usb_event = this->process_usb_events_();
  if (this->closing_) {
    // The loop stays on until the device is closed
    this->close_();
    return;
  }
  Report report;
  while (xQueueReceive(this->reports_, &report, 0) == pdTRUE)
    this->handle_report_(report);
  if (this->read_transfer_.take_done())
    this->schedule_restart_read_();
  if (this->control_transfer_.take_done())
    this->handle_control_done_();
  if (this->send_transfer_.take_done())
    this->handle_send_done_();
  if (!had_usb_event)
    this->disable_loop();
}

/// The kind of controller that has its controls on this interface
static ControllerType interface_type(const usb_intf_desc_t *interface, bool is_ds4) {
  if (is_ds4 && interface->bInterfaceClass == USB_CLASS_HID)
    return ControllerType::CONTROLLER_TYPE_DUALSHOCK_4;
  if (interface->bInterfaceClass != CLASS_VENDOR)
    return ControllerType::CONTROLLER_TYPE_NONE;
  if (interface->bInterfaceSubClass == SUBCLASS_XBOX_360 && interface->bInterfaceProtocol == PROTOCOL_XBOX_360)
    return ControllerType::CONTROLLER_TYPE_XBOX_360;
  // The other interfaces of this kind carry sound
  if (interface->bInterfaceSubClass == SUBCLASS_XBOX_ONE && interface->bInterfaceProtocol == PROTOCOL_XBOX_ONE &&
      interface->bInterfaceNumber == 0)
    return ControllerType::CONTROLLER_TYPE_XBOX_ONE;
  return ControllerType::CONTROLLER_TYPE_NONE;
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
    const ControllerType type = interface_type(interface, is_ds4);
    if (type == ControllerType::CONTROLLER_TYPE_NONE)
      continue;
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
  this->claimed_ = true;
  this->failed_reads_ = 0;
  this->start_step_ = 0;
  this->start_failures_ = 0;
  this->sequence_ = 0;
  this->sending_start_ = false;
  this->reading_.store(true);
  this->read_();
  this->start_controller_();
}

void USBGamepad::disconnect() {
  if (!this->closing_) {
    this->closing_ = true;
    this->reading_.store(false);
    this->cancel_timeout(RESTART_READ_ID);
    this->cancel_timeout(START_ID);
    this->release_controls_();
  }
  this->close_();
}

void USBGamepad::close_() {
  if (this->claimed_) {
    // Each time, since the USB task can have started one more read
    this->stop_endpoint_(this->in_endpoint_);
    this->stop_endpoint_(this->out_endpoint_);
  }
  // The host stack asserts when a device is closed during a control transfer; it ends those itself on an unplug
  if (this->read_transfer_.in_flight() || this->send_transfer_.in_flight() || this->control_transfer_.in_flight())
    return;
  if (this->claimed_) {
    // Refused for a moment after the last callback, while the USB task still counts its transfer
    if (usb_host_interface_release(this->handle_, this->device_handle_, this->interface_number_) ==
        ESP_ERR_INVALID_STATE)
      return;
    this->claimed_ = false;
  }
  this->closing_ = false;
  USBClient::disconnect();
}

void USBGamepad::on_disconnected() {
  this->read_transfer_.take_done();
  this->send_transfer_.take_done();
  this->control_transfer_.take_done();
  xQueueReset(this->reports_);
  if (this->type_ != ControllerType::CONTROLLER_TYPE_NONE) {
    ESP_LOGI(TAG, "%s controller disconnected", LOG_STR_ARG(type_name(this->type_)));
    this->type_ = ControllerType::CONTROLLER_TYPE_NONE;
    this->status_clear_warning();
  }
  USBClient::on_disconnected();
}

static uint8_t start_step_count(ControllerType type) {
  switch (type) {
    case ControllerType::CONTROLLER_TYPE_XBOX_360:
      return 2;
    case ControllerType::CONTROLLER_TYPE_XBOX_ONE:
      return 4;
    case ControllerType::CONTROLLER_TYPE_DUALSHOCK_4:
      return 1;
    default:
      return 0;
  }
}

/// Runs the next start step; each waits until the one before it has arrived.
void USBGamepad::start_controller_() {
  if (this->start_step_ < start_step_count(this->type_) && !this->send_start_step_())
    this->start_step_done_(false);
}

bool USBGamepad::send_start_step_() {
  if (this->type_ == ControllerType::CONTROLLER_TYPE_DUALSHOCK_4) {
    // Some copies send no reports until the host has read the report descriptor; its content has no use
    return this->submit_control_(
        ControlRequest::CONTROL_REQUEST_START,
        USB_BM_REQUEST_TYPE_DIR_IN | USB_BM_REQUEST_TYPE_TYPE_STANDARD | USB_BM_REQUEST_TYPE_RECIP_INTERFACE,
        USB_B_REQUEST_GET_DESCRIPTOR, DESCRIPTOR_TYPE_HID_REPORT << 8, this->interface_number_,
        std::min<size_t>(this->report_descriptor_size_, REPORT_DESCRIPTOR_SIZE));
  }
  if (this->type_ == ControllerType::CONTROLLER_TYPE_XBOX_360) {
    if (this->start_step_ == 0) {
      // Some controllers of other makers finish starting up only after this request; the answer has no use
      return this->submit_control_(
          ControlRequest::CONTROL_REQUEST_START,
          USB_BM_REQUEST_TYPE_DIR_IN | USB_BM_REQUEST_TYPE_TYPE_VENDOR | USB_BM_REQUEST_TYPE_RECIP_INTERFACE, 0x01,
          0x0100, 0, 20);
    }
    // Light the first quarter of the ring; it blinks until it is set
    this->sending_start_ = this->send_({0x01, 0x03, 0x06});
    return this->sending_start_;
  }
  // An Xbox One sends no reports before these
  if (this->start_step_ == 1) {
    const usb_device_desc_t *device;
    if (usb_host_get_device_descriptor(this->device_handle_, &device) != ESP_OK)
      return false;
    // As in xpad: needed by a controller that was used over Bluetooth before
    if (device->idVendor != VID_MICROSOFT ||
        (device->idProduct != PID_XBOX_ONE_S && device->idProduct != PID_XBOX_ELITE_2))
      this->start_step_++;
  }
  switch (this->start_step_) {
    case 0:
      this->sending_start_ = this->send_gip_({GIP_POWER, GIP_OPTION_INTERNAL, 0, 0x01, 0x00});
      break;
    case 1:
      this->sending_start_ = this->send_gip_({GIP_POWER, GIP_OPTION_INTERNAL, 0, 0x0F, 0x06});
      break;
    case 2:
      this->sending_start_ = this->send_gip_({GIP_LED, GIP_OPTION_INTERNAL, 0, 0x03, 0x00, 0x01, 0x14});
      break;
    default:
      this->sending_start_ = this->send_gip_({GIP_AUTHENTICATE, GIP_OPTION_INTERNAL, 0, 0x02, 0x01, 0x00});
      break;
  }
  return this->sending_start_;
}

void USBGamepad::start_step_done_(bool success) {
  if (success) {
    this->start_failures_ = 0;
    this->start_step_++;
    this->clear_warning_();
    this->start_controller_();
    return;
  }
  const uint32_t delay_ms = START_RETRY_MS << std::min(this->start_failures_, MAX_START_RETRY_SHIFT);
  if (this->start_failures_ < UINT8_MAX)
    this->start_failures_++;
  ESP_LOGD(TAG, "Start step %u failed, trying again in %" PRIu32 " ms", this->start_step_, delay_ms);
  this->status_set_warning(LOG_STR("the controller did not start"));
  this->set_timeout(START_ID, delay_ms, [this]() { this->start_controller_(); });
}

/// Only one control request runs at a time; false when it could not be started.
bool USBGamepad::submit_control_(ControlRequest request, uint8_t type, uint8_t code, uint16_t value, uint16_t index,
                                 uint16_t length) {
  const usb_device_desc_t *device;
  if (this->control_transfer_.phase.load() != TransferPhase::TRANSFER_PHASE_IDLE ||
      usb_host_get_device_descriptor(this->device_handle_, &device) != ESP_OK)
    return false;
  usb_transfer_t *transfer = this->control_transfer_.transfer;
  auto *setup = reinterpret_cast<usb_setup_packet_t *>(transfer->data_buffer);
  setup->bmRequestType = type;
  setup->bRequest = code;
  setup->wValue = value;
  setup->wIndex = index;
  setup->wLength = length;
  // A read that is not a whole number of packets never finishes
  transfer->num_bytes = usb_host::SETUP_PACKET_SIZE + usb_round_up_to_mps(length, device->bMaxPacketSize0);
  transfer->device_handle = this->device_handle_;
  transfer->bEndpointAddress = 0;
  this->control_request_ = request;
  this->control_transfer_.phase.store(TransferPhase::TRANSFER_PHASE_IN_FLIGHT);
  const esp_err_t err = usb_host_transfer_submit_control(this->handle_, transfer);
  if (err != ESP_OK) {
    this->control_transfer_.phase.store(TransferPhase::TRANSFER_PHASE_IDLE);
    ESP_LOGD(TAG, "Control request failed: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

void USBGamepad::handle_control_done_() {
  bool success = this->control_transfer_.succeeded();
  if (!success) {
    ESP_LOGD(TAG, "Control request failed, status %d", this->control_transfer_.transfer->status);
  }
  switch (this->control_request_) {
    case ControlRequest::CONTROL_REQUEST_START:
      // An Xbox 360 controller that does not know the request refuses it, and does not need it
      if (this->type_ == ControllerType::CONTROLLER_TYPE_XBOX_360 &&
          this->control_transfer_.transfer->status == USB_TRANSFER_STATUS_STALL)
        success = true;
      this->start_step_done_(success);
      break;
    case ControlRequest::CONTROL_REQUEST_CLEAR_OUT:
      if (!success || !this->clear_halt_(ControlRequest::CONTROL_REQUEST_CLEAR_IN, this->in_endpoint_))
        this->schedule_restart_read_();
      break;
    case ControlRequest::CONTROL_REQUEST_CLEAR_IN:
      if (success) {
        this->claim_again_();
      } else {
        this->schedule_restart_read_();
      }
      break;
  }
}

// CALLBACK CONTEXT: USB task
void USBGamepad::transfer_done(usb_transfer_t *transfer) {
  auto *gamepad = static_cast<USBGamepad *>(transfer->context);
  Transfer &owner =
      transfer == gamepad->control_transfer_.transfer ? gamepad->control_transfer_ : gamepad->send_transfer_;
  owner.phase.store(TransferPhase::TRANSFER_PHASE_DONE, std::memory_order_release);
  gamepad->enable_loop_soon_any_context();
}

/// Returns false when the packet before it is still being sent, or when it could not be started.
bool USBGamepad::send_(const uint8_t *packet, size_t length) {
  if (this->send_transfer_.phase.load() != TransferPhase::TRANSFER_PHASE_IDLE)
    return false;
  usb_transfer_t *transfer = this->send_transfer_.transfer;
  std::memcpy(transfer->data_buffer, packet, length);
  transfer->num_bytes = length;
  transfer->device_handle = this->device_handle_;
  transfer->bEndpointAddress = this->out_endpoint_;
  this->send_transfer_.phase.store(TransferPhase::TRANSFER_PHASE_IN_FLIGHT);
  const esp_err_t err = usb_host_transfer_submit(transfer);
  if (err != ESP_OK) {
    this->send_transfer_.phase.store(TransferPhase::TRANSFER_PHASE_IDLE);
    ESP_LOGD(TAG, "Sending to the controller failed: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

void USBGamepad::handle_send_done_() {
  const bool success = this->send_transfer_.succeeded();
  if (!success) {
    ESP_LOGD(TAG, "Sending to the controller failed, status %d", this->send_transfer_.transfer->status);
    // An error halts the endpoint on this side, which then refuses every transfer
    this->stop_endpoint_(this->out_endpoint_);
    usb_host_endpoint_clear(this->device_handle_, this->out_endpoint_);
  }
  if (this->sending_start_) {
    this->sending_start_ = false;
    this->start_step_done_(success);
  }
}

bool USBGamepad::send_gip_(std::initializer_list<uint8_t> packet) {
  std::array<uint8_t, 8> data{};
  std::copy(packet.begin(), packet.end(), data.begin());
  data[2] = this->sequence_++;
  return this->send_(data.data(), packet.size());
}

void USBGamepad::stop_endpoint_(uint8_t endpoint) {
  usb_host_endpoint_halt(this->device_handle_, endpoint);
  usb_host_endpoint_flush(this->device_handle_, endpoint);
}

// CALLBACK CONTEXT: USB task
void USBGamepad::read_done(usb_transfer_t *transfer) {
  auto *gamepad = static_cast<USBGamepad *>(transfer->context);
  if (transfer->status == USB_TRANSFER_STATUS_COMPLETED && gamepad->reading_.load()) {
    Report report;
    report.length = std::min<size_t>(transfer->actual_num_bytes, REPORT_SIZE);
    std::memcpy(report.data.data(), transfer->data_buffer, report.length);
    // Without room the oldest report goes, since the last one says what is pressed now
    if (xQueueSend(gamepad->reports_, &report, 0) != pdTRUE) {
      Report oldest;
      xQueueReceive(gamepad->reports_, &oldest, 0);
      xQueueSend(gamepad->reports_, &report, 0);
    }
    if (usb_host_transfer_submit(transfer) == ESP_OK) {
      gamepad->enable_loop_soon_any_context();
      return;
    }
  }
  gamepad->read_transfer_.phase.store(TransferPhase::TRANSFER_PHASE_DONE, std::memory_order_release);
  gamepad->enable_loop_soon_any_context();
}

/// Starts reading; after that read_done() keeps it going until a read fails.
void USBGamepad::read_() {
  usb_transfer_t *transfer = this->read_transfer_.transfer;
  transfer->callback = read_done;
  transfer->num_bytes = this->in_packet_size_;
  transfer->device_handle = this->device_handle_;
  transfer->bEndpointAddress = this->in_endpoint_;
  this->read_transfer_.phase.store(TransferPhase::TRANSFER_PHASE_IN_FLIGHT);
  const esp_err_t err = usb_host_transfer_submit(transfer);
  if (err != ESP_OK) {
    this->read_transfer_.phase.store(TransferPhase::TRANSFER_PHASE_IDLE);
    ESP_LOGD(TAG, "Reading could not start: %s", esp_err_to_name(err));
    this->schedule_restart_read_();
  }
}

void USBGamepad::schedule_restart_read_() {
  this->set_timeout(RESTART_READ_ID, this->failed_reads_ == 0 ? FIRST_RESTART_READ_MS : RESTART_READ_MS,
                    [this]() { this->restart_read_(); });
}

// The first time only this side starts again; after that the endpoints of the controller and the host channels too
void USBGamepad::restart_read_() {
  const uint8_t attempt = this->failed_reads_;
  if (attempt < UINT8_MAX)
    this->failed_reads_++;
  if (this->read_error_log_.allow(App.get_loop_component_start_time())) {
    ESP_LOGW(TAG, "Reading failed with status %d, trying again", this->read_transfer_.transfer->status);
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
  if (!this->clear_halt_(ControlRequest::CONTROL_REQUEST_CLEAR_OUT, this->out_endpoint_))
    this->schedule_restart_read_();
}

bool USBGamepad::clear_halt_(ControlRequest request, uint8_t endpoint) {
  return this->submit_control_(request, USB_BM_REQUEST_TYPE_RECIP_ENDPOINT, USB_B_REQUEST_CLEAR_FEATURE, ENDPOINT_HALT,
                               endpoint);
}

/// Takes new host channels, whose data toggles match the endpoints that were just cleared.
void USBGamepad::claim_again_() {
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
    this->schedule_restart_read_();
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

/// Nothing is wrong anymore once the controller is read and its start steps have arrived.
void USBGamepad::clear_warning_() {
  if (this->failed_reads_ == 0 && this->start_failures_ == 0)
    this->status_clear_warning();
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
  if (this->failed_reads_ != 0) {
    ESP_LOGI(TAG, "Reading works again after attempt %u", this->failed_reads_);
    this->failed_reads_ = 0;
    this->clear_warning_();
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
  // For each report, so that a short pull of a trigger is not missed when the loop is late
  this->update_axes_(this->gamepad_state_.axes);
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
