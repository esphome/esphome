#include "usb_uvc.h"

#ifdef USE_USB_UVC_CONTROLS

#include <cinttypes>

#include <usb/usb_host.h>

#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

#include "control_values.h"

namespace esphome::usb_uvc {

ESPHOME_LOG_TAG(TAG, "usb_uvc.controls");

struct ControlInfo {
  bool terminal;     // of the camera terminal; otherwise of the processing unit
  uint8_t selector;  // USB Video Class 1.5, tables A-12 and A-13
  uint8_t bit;       // in bmControls of the unit
  bool is_signed;
  ValueType type;
  Control partner{CONTROL_COUNT};  // the automatic mode that sets this value, or the value that this mode sets
};

// In the order of Control
static constexpr ControlInfo CONTROLS[CONTROL_COUNT] = {
    {false, 0x02, 0, true, ValueType::VALUE_TYPE_PERCENT},                                     // brightness
    {false, 0x03, 1, false, ValueType::VALUE_TYPE_PERCENT},                                    // contrast
    {false, 0x07, 3, false, ValueType::VALUE_TYPE_PERCENT},                                    // saturation
    {false, 0x06, 2, true, ValueType::VALUE_TYPE_PERCENT},                                     // hue
    {false, 0x08, 4, false, ValueType::VALUE_TYPE_PERCENT},                                    // sharpness
    {false, 0x09, 5, false, ValueType::VALUE_TYPE_PERCENT},                                    // gamma
    {false, 0x04, 9, false, ValueType::VALUE_TYPE_PERCENT},                                    // gain
    {false, 0x01, 8, false, ValueType::VALUE_TYPE_PERCENT},                                    // backlight comp.
    {true, 0x06, 5, false, ValueType::VALUE_TYPE_PERCENT, CONTROL_AUTO_FOCUS},                 // focus
    {true, 0x0B, 9, false, ValueType::VALUE_TYPE_PERCENT},                                     // zoom
    {false, 0x0A, 6, false, ValueType::VALUE_TYPE_KELVIN, CONTROL_AUTO_WHITE_BALANCE},         // white balance
    {true, 0x04, 3, false, ValueType::VALUE_TYPE_MILLISECONDS, CONTROL_AUTO_EXPOSURE},         // exposure time
    {false, 0x0B, 12, false, ValueType::VALUE_TYPE_INDEX, CONTROL_WHITE_BALANCE_TEMPERATURE},  // auto white b.
    {true, 0x02, 1, false, ValueType::VALUE_TYPE_EXPOSURE_MODE, CONTROL_EXPOSURE_TIME},        // auto exposure
    {true, 0x08, 17, false, ValueType::VALUE_TYPE_INDEX, CONTROL_FOCUS},                       // auto focus
    {false, 0x05, 10, false, ValueType::VALUE_TYPE_INDEX},                                     // power line freq.
};

PROGMEM_STRING_TABLE(ControlStrings, "Brightness", "Contrast", "Saturation", "Hue", "Sharpness", "Gamma", "Gain",
                     "Backlight compensation", "Focus", "Zoom", "White balance temperature", "Exposure time",
                     "Automatic white balance", "Automatic exposure", "Automatic focus", "Power line frequency");
static_assert(ControlStrings::COUNT == CONTROL_COUNT, "ControlStrings must follow Control");

static const LogString *control_name(Control control) { return ControlStrings::get_log_str(control); }

static constexpr uint32_t control_bit(Control control) { return 1UL << control; }

uint32_t UVCCamera::control_entities_() const {
  uint32_t entities = 0;
#ifdef USE_NUMBER
  for (uint8_t i = 0; i != CONTROL_FIRST_SWITCH; i++) {
    if (this->control_numbers_[i] != nullptr)
      entities |= control_bit(static_cast<Control>(i));
  }
#endif
#ifdef USE_SWITCH
  for (uint8_t i = CONTROL_FIRST_SWITCH; i != CONTROL_POWER_LINE_FREQUENCY; i++) {
    if (this->control_switches_[i - CONTROL_FIRST_SWITCH] != nullptr)
      entities |= control_bit(static_cast<Control>(i));
  }
#endif
#ifdef USE_SELECT
  if (this->power_line_frequency_select_ != nullptr)
    entities |= control_bit(CONTROL_POWER_LINE_FREQUENCY);
#endif
  return entities;
}

void UVCCamera::setup_controls_() {
#ifdef USE_SWITCH
  for (switch_::Switch *entity : this->control_switches_) {
    if (entity != nullptr)
      entity->restore();
  }
#endif
}

void UVCCamera::connect_controls_(uint8_t address, uint8_t index) {
  ControlUnits units;
  // The driver keeps its device handle private; a client of our own reads the descriptor
  usb_host_client_handle_t client = nullptr;
  usb_host_client_config_t config{};
  config.max_num_event_msg = 1;
  config.async.client_event_callback = [](const usb_host_client_event_msg_t *, void *) {};
  esp_err_t err = usb_host_client_register(&config, &client);
  if (err == ESP_OK) {
    usb_device_handle_t device;
    err = usb_host_device_open(client, address, &device);
    if (err == ESP_OK) {
      const usb_config_desc_t *desc;
      err = usb_host_get_active_config_descriptor(device, &desc);
      if (err == ESP_OK)
        units = find_control_units(reinterpret_cast<const uint8_t *>(desc), desc->wTotalLength, index);
      usb_host_device_close(client, device);
    }
    usb_host_client_deregister(client);
  }
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Reading the controls of the camera failed: %s", esp_err_to_name(err));
  }
  this->processing_unit_ = units.processing_unit;
  this->camera_terminal_ = units.camera_terminal;
  this->automatic_on_ = 0;

  this->changed_.store(0);
  uint32_t read = this->control_entities_();
  for (uint8_t i = 0; i != CONTROL_FIRST_SWITCH; i++) {
    // Whether a value can be written depends on its automatic mode
    if ((read & control_bit(static_cast<Control>(i))) != 0 && CONTROLS[i].partner != CONTROL_COUNT)
      read |= control_bit(CONTROLS[i].partner);
  }
  this->transfer_controls_(read, this->wanted_.load());
}

void UVCCamera::write_controls_() {
  const uint32_t changed = this->changed_.exchange(0);
  this->transfer_controls_(changed, changed);
}

void UVCCamera::transfer_controls_(uint32_t read, uint32_t write) {
  const uint32_t entities = this->control_entities_();
  // Backwards, so that an automatic mode comes before the value it sets
  for (uint8_t i = CONTROL_COUNT; i-- != 0;) {
    const auto control = static_cast<Control>(i);
    const Control partner = CONTROLS[i].partner;
    const uint32_t bit = control_bit(control);
    if (((read | write) & bit) == 0)
      continue;
    // The camera sets this value itself now. The wanted one is written once the automatic mode goes off.
    if ((write & bit) != 0 && partner != CONTROL_COUNT && (this->automatic_on_ & control_bit(partner)) != 0) {
      ESP_LOGD(TAG, "%s: used once the automatic mode is off", LOG_STR_ARG(control_name(control)));
      write &= ~bit;
    }
    this->transfer_control_(control, (write & bit) != 0);
    if (i >= CONTROL_FIRST_SWITCH && partner != CONTROL_COUNT && (write & bit) != 0) {
      read |= entities & control_bit(partner);
      write |= this->wanted_.load() & control_bit(partner);
    }
  }
  if (this->to_publish_.load() != 0)
    this->enable_loop_soon_any_context();
}

void UVCCamera::transfer_control_(Control control, bool write) {
  const ControlInfo &info = CONTROLS[control];
  const uint8_t unit = info.terminal ? this->camera_terminal_ : this->processing_unit_;
  const uint8_t length = control_length(info.type);
  bool supported = false;
  // Asking for a control that a camera does not have logs an error in the USB library
  if (unit == 0 || uvc_host_stream_unit_supports_control(this->stream_, unit, info.bit, &supported) != ESP_OK ||
      !supported) {
    // The wanted value stays for a later camera that has the control
    if (write) {
      ESP_LOGW(TAG, "%s: not supported by this camera", LOG_STR_ARG(control_name(control)));
    }
    // Also when only reading, so that the value of an earlier camera is not shown
    this->finish_control_(control, NAN);
    return;
  }
  auto request = [&](uvc_host_req_code_t code, int32_t *value) {
    uint8_t data[4]{};
    const esp_err_t err = uvc_host_stream_unit_ctrl(this->stream_, unit, info.selector, code, data, length);
    if (err == ESP_OK)
      *value = decode_control(data, info.is_signed);
    return err == ESP_OK;
  };
  ControlRange range;
  if (has_range(info.type) && (!request(UVC_HOST_REQ_GET_MIN, &range.min) ||
                               !request(UVC_HOST_REQ_GET_MAX, &range.max) || range.max <= range.min)) {
    ESP_LOGW(TAG, "%s: the camera reports no range", LOG_STR_ARG(control_name(control)));
    this->finish_control_(control, NAN);
    return;
  }
  if (info.type != ValueType::VALUE_TYPE_INDEX)
    request(UVC_HOST_REQ_GET_RES, &range.step);

  if (write) {
    const int32_t raw = control_to_raw(this->wanted_values_[control].load(), info.type, range);
    uint8_t data[4];
    put_le32(data, raw);
    const esp_err_t err =
        uvc_host_stream_unit_ctrl(this->stream_, unit, info.selector, UVC_HOST_REQ_SET_CUR, data, length);
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "%s: the camera refused the value: %s", LOG_STR_ARG(control_name(control)), esp_err_to_name(err));
    }
  }
  int32_t raw = 0;
  if (!request(UVC_HOST_REQ_GET_CUR, &raw)) {
    ESP_LOGW(TAG, "%s: reading the value failed", LOG_STR_ARG(control_name(control)));
    this->finish_control_(control, NAN);
    return;
  }
  ESP_LOGV(TAG, "%s: %" PRId32 " (%" PRId32 " to %" PRId32 ")", LOG_STR_ARG(control_name(control)), raw, range.min,
           range.max);
  float value = control_from_raw(raw, info.type, range);
  // Several percentages can be one step of the camera; the one that was asked for stays, so that small increments add
  // up
  if (info.type == ValueType::VALUE_TYPE_PERCENT && (this->wanted_.load() & control_bit(control)) != 0) {
    const float wanted = this->wanted_values_[control].load();
    if (control_to_raw(wanted, info.type, range) == raw)
      value = wanted;
  }
  if (control >= CONTROL_FIRST_SWITCH) {
    if (value != 0.0f) {
      this->automatic_on_ |= control_bit(control);
    } else {
      this->automatic_on_ &= ~control_bit(control);
    }
  }
  this->finish_control_(control, value);
}

void UVCCamera::finish_control_(Control control, float value) {
  this->current_values_[control].store(value);
  this->to_publish_ |= control_bit(control);
}

void UVCCamera::set_control(Control control, float value) {
  // A number without a value, of a control that the last camera did not have, stays so when it is incremented
  if (std::isnan(value))
    return;
  this->wanted_values_[control].store(value);
  this->wanted_ |= control_bit(control);
  this->changed_ |= control_bit(control);
  // Before setup() there is no worker yet; it writes the value when a camera connects
  if (this->worker_.is_created())
    xTaskNotifyGive(this->worker_.get_handle());
  // With a camera, the value is published once the camera has it. The infrared camera does not get these values.
  const StreamState state = this->state_.load();
  if (state == StreamState::STREAM_STATE_IDLE || state == StreamState::STREAM_STATE_CLOSING ||
      this->is_infrared_open_())
    this->publish_control_(control, value);
}

void UVCCamera::publish_controls_() {
  if (this->to_publish_.load() == 0)
    return;
  // A control that was changed again is published after that change
  const uint32_t to_publish = this->to_publish_.exchange(0) & ~this->changed_.load();
  for (uint8_t i = 0; i != CONTROL_COUNT; i++) {
    const auto control = static_cast<Control>(i);
    if ((to_publish & control_bit(control)) != 0)
      this->publish_control_(control, this->current_values_[i].load());
  }
}

void UVCCamera::publish_control_(Control control, float value) {
#ifdef USE_NUMBER
  if (control < CONTROL_FIRST_SWITCH && this->control_numbers_[control] != nullptr)
    this->control_numbers_[control]->publish_state(value);
#endif
  // Only a number can show that the camera does not have the control
  if (std::isnan(value))
    return;
#ifdef USE_SWITCH
  if (control >= CONTROL_FIRST_SWITCH && control < CONTROL_POWER_LINE_FREQUENCY &&
      this->control_switches_[control - CONTROL_FIRST_SWITCH] != nullptr)
    this->control_switches_[control - CONTROL_FIRST_SWITCH]->publish_state(value != 0.0f);
#endif
#ifdef USE_SELECT
  if (control == CONTROL_POWER_LINE_FREQUENCY && this->power_line_frequency_select_ != nullptr)
    this->power_line_frequency_select_->publish_state(static_cast<size_t>(value));
#endif
}

}  // namespace esphome::usb_uvc

#endif
