#include "usb_gamepad.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include <algorithm>
#include <cinttypes>

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "ds4_protocol.h"
#include "usb/usb_helpers.h"

namespace esphome::usb_gamepad {

ESPHOME_LOG_TAG(TAG, "usb_gamepad");

static constexpr UBaseType_t REPORT_QUEUE_SIZE = 16;
// The automations of a report can take longer than the next report needs to arrive
static constexpr uint8_t MAX_REPORTS_PER_LOOP = 4;
static constexpr uint32_t RESTART_READ_ID = 0;
static constexpr uint32_t START_ID = 1;
static constexpr uint32_t WATCHDOG_ID = 2;
static constexpr uint32_t FIRST_RESTART_READ_MS = 10;
static constexpr uint32_t RESTART_READ_MS = 500;
static constexpr uint32_t WATCHDOG_INTERVAL_MS = 500;
static constexpr uint32_t MAX_SILENCE_MS = 1000;
// A failed start is tried again after 100 ms, then after twice as long each time, up to 6.4 s
static constexpr uint32_t START_RETRY_MS = 100;
static constexpr uint8_t MAX_START_RETRY_SHIFT = 6;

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

static const LogString *type_name(ControllerType type) {
  switch (type) {
    case ControllerType::CONTROLLER_TYPE_DUALSHOCK_4:
      return LOG_STR("DualShock 4");
    default:
      return LOG_STR("none");
  }
}

void USBGamepad::setup() {
  this->reports_ = xQueueCreate(REPORT_QUEUE_SIZE, sizeof(GamepadState));
  if (this->reports_ == nullptr) {
    this->mark_failed(LOG_STR("Failed to create the report queue"));
    return;
  }
  if (!this->allocate_(this->read_transfer_, REPORT_SIZE) ||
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
  GamepadState state;
  for (uint8_t i = 0; i < MAX_REPORTS_PER_LOOP && xQueueReceive(this->reports_, &state, 0) == pdTRUE; i++)
    this->handle_report_(state);
  if (this->read_transfer_.take_done())
    this->schedule_restart_read_();
  if (this->control_transfer_.take_done())
    this->handle_control_done_();
  if (!had_usb_event && uxQueueMessagesWaiting(this->reports_) == 0)
    this->disable_loop();
}

bool USBGamepad::find_interface_() {
  const usb_config_desc_t *config;
  if (usb_host_get_active_config_descriptor(this->device_handle_, &config) != ESP_OK)
    return false;
  const usb_device_desc_t *device;
  if (usb_host_get_device_descriptor(this->device_handle_, &device) != ESP_OK)
    return false;
  if (device->idVendor != VID_SONY || (device->idProduct != PID_DUALSHOCK_4 && device->idProduct != PID_DUALSHOCK_4_V2))
    return false;
  int offset = 0;
  const auto *descriptor = reinterpret_cast<const usb_standard_desc_t *>(config);
  while ((descriptor = usb_parse_next_descriptor_of_type(descriptor, config->wTotalLength,
                                                         USB_B_DESCRIPTOR_TYPE_INTERFACE, &offset)) != nullptr) {
    const auto *interface = reinterpret_cast<const usb_intf_desc_t *>(descriptor);
    if (interface->bAlternateSetting != 0 || interface->bInterfaceClass != USB_CLASS_HID)
      continue;
    this->in_endpoint_ = 0;
    for (int i = 0; i < interface->bNumEndpoints; i++) {
      int endpoint_offset = offset;
      const auto *endpoint =
          usb_parse_endpoint_descriptor_by_index(interface, i, config->wTotalLength, &endpoint_offset);
      if (endpoint == nullptr || USB_EP_DESC_GET_XFERTYPE(endpoint) != USB_TRANSFER_TYPE_INTR ||
          USB_EP_DESC_GET_EP_DIR(endpoint) == 0)
        continue;
      this->in_endpoint_ = endpoint->bEndpointAddress;
      this->in_packet_size_ = std::min<size_t>(USB_EP_DESC_GET_MPS(endpoint), REPORT_SIZE);
    }
    if (this->in_endpoint_ == 0)
      continue;
    int hid_offset = offset;
    const auto *hid =
        usb_parse_next_descriptor_of_type(descriptor, config->wTotalLength, DESCRIPTOR_TYPE_HID, &hid_offset);
    if (hid == nullptr || hid->bLength < HID_REPORT_LENGTH_OFFSET + 2)
      continue;
    const auto *length = reinterpret_cast<const uint8_t *>(hid) + HID_REPORT_LENGTH_OFFSET;
    this->report_descriptor_size_ = encode_uint16(length[1], length[0]);
    this->interface_number_ = interface->bInterfaceNumber;
    this->type_ = ControllerType::CONTROLLER_TYPE_DUALSHOCK_4;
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
  this->start_failures_ = 0;
  this->repeats_reports_.store(false);
  this->reading_.store(true);
  this->read_();
  this->start_controller_();
  this->set_interval(WATCHDOG_ID, WATCHDOG_INTERVAL_MS, [this]() { this->check_silence_(); });
}

void USBGamepad::disconnect() {
  if (!this->closing_) {
    this->closing_ = true;
    this->reading_.store(false);
    this->cancel_timeout(RESTART_READ_ID);
    this->cancel_timeout(START_ID);
    this->cancel_interval(WATCHDOG_ID);
    this->release_controls_();
  }
  this->close_();
}

void USBGamepad::close_() {
  // Each time, since the USB task can have started one more read
  if (this->claimed_)
    this->stop_endpoint_(this->in_endpoint_);
  // The host stack asserts when a device is closed during a control transfer; it ends those itself on an unplug
  if (this->read_transfer_.in_flight() || this->control_transfer_.in_flight())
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
  this->control_transfer_.take_done();
  xQueueReset(this->reports_);
  if (this->type_ != ControllerType::CONTROLLER_TYPE_NONE) {
    ESP_LOGI(TAG, "%s controller disconnected", LOG_STR_ARG(type_name(this->type_)));
    this->type_ = ControllerType::CONTROLLER_TYPE_NONE;
    this->status_clear_warning();
  }
  USBClient::on_disconnected();
}

/// Some copies send no reports until the host has read the report descriptor; its content has no use.
void USBGamepad::start_controller_() {
  if (!this->submit_control_(
          ControlRequest::CONTROL_REQUEST_START,
          USB_BM_REQUEST_TYPE_DIR_IN | USB_BM_REQUEST_TYPE_TYPE_STANDARD | USB_BM_REQUEST_TYPE_RECIP_INTERFACE,
          USB_B_REQUEST_GET_DESCRIPTOR, DESCRIPTOR_TYPE_HID_REPORT << 8, this->interface_number_,
          std::min<size_t>(this->report_descriptor_size_, REPORT_DESCRIPTOR_SIZE)))
    this->start_done_(false);
}

void USBGamepad::start_done_(bool success) {
  if (success) {
    this->start_failures_ = 0;
    this->clear_warning_();
    return;
  }
  const uint32_t delay_ms = START_RETRY_MS << std::min(this->start_failures_, MAX_START_RETRY_SHIFT);
  if (this->start_failures_ < UINT8_MAX)
    this->start_failures_++;
  ESP_LOGD(TAG, "Starting the controller failed, trying again in %" PRIu32 " ms", delay_ms);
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
  transfer->callback = control_done;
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
  const bool success = this->control_transfer_.succeeded();
  if (!success) {
    ESP_LOGD(TAG, "Control request failed, status %d", this->control_transfer_.transfer->status);
  }
  switch (this->control_request_) {
    case ControlRequest::CONTROL_REQUEST_START:
      this->start_done_(success);
      break;
    case ControlRequest::CONTROL_REQUEST_CLEAR_HALT:
      if (success) {
        this->claim_again_();
      } else {
        this->schedule_restart_read_();
      }
      break;
  }
}

// CALLBACK CONTEXT: USB task
void USBGamepad::control_done(usb_transfer_t *transfer) {
  auto *gamepad = static_cast<USBGamepad *>(transfer->context);
  gamepad->control_transfer_.phase.store(TransferPhase::TRANSFER_PHASE_DONE, std::memory_order_release);
  gamepad->enable_loop_soon_any_context();
}

void USBGamepad::stop_endpoint_(uint8_t endpoint) {
  usb_host_endpoint_halt(this->device_handle_, endpoint);
  usb_host_endpoint_flush(this->device_handle_, endpoint);
}

// CALLBACK CONTEXT: USB task
void USBGamepad::read_done(usb_transfer_t *transfer) {
  auto *gamepad = static_cast<USBGamepad *>(transfer->context);
  if (transfer->status == USB_TRANSFER_STATUS_COMPLETED && gamepad->reading_.load()) {
    gamepad->last_report_ms_.store(millis());
    gamepad->queue_report_(transfer->data_buffer, transfer->actual_num_bytes);
    if (usb_host_transfer_submit(transfer) == ESP_OK)
      return;
  }
  gamepad->read_transfer_.phase.store(TransferPhase::TRANSFER_PHASE_DONE, std::memory_order_release);
  gamepad->enable_loop_soon_any_context();
}

// CALLBACK CONTEXT: USB task
void USBGamepad::queue_report_(const uint8_t *data, size_t length) {
  GamepadState state = this->queued_state_;
  if (!parse_ds4(data, length, state))
    return;
  // A controller sends reports all the time; one that changes nothing must not wake the main loop
  if (!this->first_report_ && state == this->queued_state_) {
    this->repeats_reports_.store(true);
    return;
  }
  this->first_report_ = false;
  this->queued_state_ = state;
  // Without room the oldest report goes, since the last one says what is pressed now
  if (xQueueSend(this->reports_, &state, 0) != pdTRUE) {
    GamepadState oldest;
    xQueueReceive(this->reports_, &oldest, 0);
    xQueueSend(this->reports_, &state, 0);
  }
  this->enable_loop_soon_any_context();
}

/// Starts reading; after that read_done() keeps it going until a read fails.
void USBGamepad::read_() {
  this->first_report_ = true;
  this->last_report_ms_.store(millis());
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

/// A read can stay pending without an error (espressif/esp-usb#627). Stopping it makes it fail, and so start again.
void USBGamepad::check_silence_() {
  // Only a controller that repeats its reports is known to be stuck when it is silent
  if (!this->repeats_reports_.load() || !this->read_transfer_.in_flight())
    return;
  // Read before the clock, since the USB task can store a newer time in between
  const uint32_t last_report_ms = this->last_report_ms_.load();
  if (millis() - last_report_ms <= MAX_SILENCE_MS)
    return;
  ESP_LOGD(TAG, "No reports anymore, stopping the read");
  this->stop_endpoint_(this->in_endpoint_);
}

void USBGamepad::schedule_restart_read_() {
  this->set_timeout(RESTART_READ_ID, this->failed_reads_ == 0 ? FIRST_RESTART_READ_MS : RESTART_READ_MS,
                    [this]() { this->restart_read_(); });
}

// The first time only this side starts again; after that the endpoint of the controller and the host channel too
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
  // Reports from before the failure say nothing about the controls now
  xQueueReset(this->reports_);
  // A held button or stick must not stay on while nothing is known about it
  this->release_controls_();
  this->status_set_warning(LOG_STR("no reports from the controller"));
  if (!this->submit_control_(ControlRequest::CONTROL_REQUEST_CLEAR_HALT, USB_BM_REQUEST_TYPE_RECIP_ENDPOINT,
                             USB_B_REQUEST_CLEAR_FEATURE, ENDPOINT_HALT, this->in_endpoint_))
    this->schedule_restart_read_();
}

/// Takes a new host channel, whose data toggle matches the endpoint that was just cleared.
void USBGamepad::claim_again_() {
  esp_err_t err = ESP_OK;
  if (this->claimed_) {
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
  // First, so that the automations of the buttons see the sticks in the middle too
  this->gamepad_state_.axes = {};
  this->update_buttons_(0);
  this->update_axes_(this->gamepad_state_.axes);
}

/// Nothing is wrong anymore once the controller is read and has started.
void USBGamepad::clear_warning_() {
  if (this->failed_reads_ == 0 && this->start_failures_ == 0)
    this->status_clear_warning();
}

void USBGamepad::handle_report_(const GamepadState &state) {
  if (this->failed_reads_ != 0) {
    ESP_LOGI(TAG, "Reading works again after attempt %u", this->failed_reads_);
    this->failed_reads_ = 0;
    this->clear_warning_();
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
