#include "usb_uvc.h"

#ifdef USE_USB_UVC_CONTROLS

#include <algorithm>
#include <cmath>

#include <usb/usb_host.h>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::usb_uvc {

ESPHOME_LOG_TAG(TAG, "usb_uvc.controls");

// USB Video Class 1.5, tables 3-4 and 3-6: descriptors of a video control interface
static constexpr uint8_t DESC_TYPE_CS_INTERFACE = 0x24;
static constexpr uint8_t VC_INPUT_TERMINAL = 0x02;
static constexpr uint8_t VC_PROCESSING_UNIT = 0x05;
static constexpr uint8_t SUBCLASS_VIDEO_CONTROL = 0x01;
// Bits of the auto-exposure mode control
static constexpr uint8_t EXPOSURE_MODE_MANUAL = 0x01;
static constexpr uint8_t EXPOSURE_MODE_AUTO = 0x02;
static constexpr uint8_t EXPOSURE_MODE_SHUTTER_PRIORITY = 0x04;
static constexpr uint8_t EXPOSURE_MODE_APERTURE_PRIORITY = 0x08;

/// How the value of an entity relates to the value of the camera.
enum class ValueType : uint8_t {
  VALUE_TYPE_PERCENT,        // 0 to 100 % of the range the camera reports
  VALUE_TYPE_KELVIN,         // the value itself
  VALUE_TYPE_MILLISECONDS,   // the camera counts in 0.1 ms
  VALUE_TYPE_INDEX,          // the value itself, also for on and off
  VALUE_TYPE_EXPOSURE_MODE,  // one bit for each mode
};

struct ControlInfo {
  bool terminal;     // of the camera terminal; otherwise of the processing unit
  uint8_t selector;  // USB Video Class 1.5, tables A-12 and A-13
  uint8_t bit;       // in bmControls of the unit
  uint8_t length;
  bool is_signed;
  ValueType type;
};

// In the order of Control
static constexpr ControlInfo CONTROLS[CONTROL_COUNT] = {
    {false, 0x02, 0, 2, true, ValueType::VALUE_TYPE_PERCENT},        // brightness
    {false, 0x03, 1, 2, false, ValueType::VALUE_TYPE_PERCENT},       // contrast
    {false, 0x07, 3, 2, false, ValueType::VALUE_TYPE_PERCENT},       // saturation
    {false, 0x06, 2, 2, true, ValueType::VALUE_TYPE_PERCENT},        // hue
    {false, 0x08, 4, 2, false, ValueType::VALUE_TYPE_PERCENT},       // sharpness
    {false, 0x09, 5, 2, false, ValueType::VALUE_TYPE_PERCENT},       // gamma
    {false, 0x04, 9, 2, false, ValueType::VALUE_TYPE_PERCENT},       // gain
    {false, 0x01, 8, 2, false, ValueType::VALUE_TYPE_PERCENT},       // backlight compensation
    {true, 0x06, 5, 2, false, ValueType::VALUE_TYPE_PERCENT},        // focus
    {true, 0x0B, 9, 2, false, ValueType::VALUE_TYPE_PERCENT},        // zoom
    {false, 0x0A, 6, 2, false, ValueType::VALUE_TYPE_KELVIN},        // white balance temperature
    {true, 0x04, 3, 4, false, ValueType::VALUE_TYPE_MILLISECONDS},   // exposure time
    {false, 0x0B, 12, 1, false, ValueType::VALUE_TYPE_INDEX},        // automatic white balance
    {true, 0x02, 1, 1, false, ValueType::VALUE_TYPE_EXPOSURE_MODE},  // automatic exposure
    {true, 0x08, 17, 1, false, ValueType::VALUE_TYPE_INDEX},         // automatic focus
    {false, 0x05, 10, 1, false, ValueType::VALUE_TYPE_INDEX},        // power line frequency
};

static const LogString *control_name(Control control) {
  switch (control) {
    case CONTROL_BRIGHTNESS:
      return LOG_STR("Brightness");
    case CONTROL_CONTRAST:
      return LOG_STR("Contrast");
    case CONTROL_SATURATION:
      return LOG_STR("Saturation");
    case CONTROL_HUE:
      return LOG_STR("Hue");
    case CONTROL_SHARPNESS:
      return LOG_STR("Sharpness");
    case CONTROL_GAMMA:
      return LOG_STR("Gamma");
    case CONTROL_GAIN:
      return LOG_STR("Gain");
    case CONTROL_BACKLIGHT_COMPENSATION:
      return LOG_STR("Backlight compensation");
    case CONTROL_FOCUS:
      return LOG_STR("Focus");
    case CONTROL_ZOOM:
      return LOG_STR("Zoom");
    case CONTROL_WHITE_BALANCE_TEMPERATURE:
      return LOG_STR("White balance temperature");
    case CONTROL_EXPOSURE_TIME:
      return LOG_STR("Exposure time");
    case CONTROL_AUTO_WHITE_BALANCE:
      return LOG_STR("Automatic white balance");
    case CONTROL_AUTO_EXPOSURE:
      return LOG_STR("Automatic exposure");
    case CONTROL_AUTO_FOCUS:
      return LOG_STR("Automatic focus");
    default:
      return LOG_STR("Power line frequency");
  }
}

/// The driver finds units by GUID or terminal type, but not the processing unit, so read the descriptor.
static void find_units(const usb_config_desc_t *config, uint8_t index, uint8_t *processing_unit,
                       uint8_t *camera_terminal) {
  const auto *data = reinterpret_cast<const uint8_t *>(config);
  int camera = -1;
  bool in_camera = false;
  for (size_t pos = 0; pos + 2 < config->wTotalLength;) {
    const uint8_t *desc = data + pos;
    if (desc[0] < 2 || pos + desc[0] > config->wTotalLength)
      return;
    if (desc[1] == USB_B_DESCRIPTOR_TYPE_INTERFACE && desc[0] >= sizeof(usb_intf_desc_t)) {
      const auto *intf = reinterpret_cast<const usb_intf_desc_t *>(desc);
      const bool control =
          intf->bInterfaceClass == USB_CLASS_VIDEO && intf->bInterfaceSubClass == SUBCLASS_VIDEO_CONTROL;
      if (control)
        camera++;
      in_camera = control && camera == index;
    } else if (in_camera && desc[1] == DESC_TYPE_CS_INTERFACE && desc[0] >= 6) {
      if (desc[2] == VC_PROCESSING_UNIT) {
        *processing_unit = desc[3];
      } else if (desc[2] == VC_INPUT_TERMINAL && encode_uint16(desc[5], desc[4]) == UVC_HOST_ITT_CAMERA) {
        *camera_terminal = desc[3];
      }
    }
    pos += desc[0];
  }
}

static int32_t decode_value(const uint8_t *data, const ControlInfo &info) {
  uint32_t value = 0;
  for (uint8_t i = 0; i < info.length; i++)
    value |= static_cast<uint32_t>(data[i]) << (8 * i);
  return info.is_signed ? static_cast<int16_t>(value) : static_cast<int32_t>(value);
}

void UVCCamera::connect_controls_(uint8_t address, uint8_t index) {
  this->processing_unit_ = 0;
  this->camera_terminal_ = 0;
  // The driver keeps its device handle private; a client of our own reads the descriptor
  usb_host_client_handle_t client = nullptr;
  usb_host_client_config_t config{};
  config.max_num_event_msg = 1;
  config.async.client_event_callback = [](const usb_host_client_event_msg_t *, void *) {};
  if (usb_host_client_register(&config, &client) != ESP_OK)
    return;
  usb_device_handle_t device;
  if (usb_host_device_open(client, address, &device) == ESP_OK) {
    const usb_config_desc_t *desc;
    if (usb_host_get_active_config_descriptor(device, &desc) == ESP_OK)
      find_units(desc, index, &this->processing_unit_, &this->camera_terminal_);
    usb_host_device_close(client, device);
  }
  usb_host_client_deregister(client);

  this->changed_.store(0);
  const uint32_t wanted = this->wanted_.load();
  // Backwards, so that an automatic mode is off before its value is written
  for (int i = CONTROL_COUNT - 1; i >= 0; i--)
    this->transfer_control_(static_cast<Control>(i), (wanted & (1U << i)) != 0);
}

void UVCCamera::write_controls_() {
  const uint32_t changed = this->changed_.exchange(0);
  for (int i = CONTROL_COUNT - 1; i >= 0; i--) {
    if ((changed & (1U << i)) != 0)
      this->transfer_control_(static_cast<Control>(i), true);
  }
}

void UVCCamera::transfer_control_(Control control, bool write) {
  const ControlInfo &info = CONTROLS[control];
  const uint8_t unit = info.terminal ? this->camera_terminal_ : this->processing_unit_;
  bool supported = false;
  // Asking for a control that a camera does not have logs an error in the USB library
  if (unit == 0 || uvc_host_stream_unit_supports_control(this->stream_, unit, info.bit, &supported) != ESP_OK ||
      !supported) {
    if (write) {
      ESP_LOGW(TAG, "%s: not supported by this camera", LOG_STR_ARG(control_name(control)));
    }
    return;
  }
  auto request = [&](uvc_host_req_code_t code, int32_t *value) {
    uint8_t data[4]{};
    const esp_err_t err = uvc_host_stream_unit_ctrl(this->stream_, unit, info.selector, code, data, info.length);
    if (err == ESP_OK)
      *value = decode_value(data, info);
    return err == ESP_OK;
  };
  int32_t min = 0, max = 0, step = 1;
  if (info.type != ValueType::VALUE_TYPE_INDEX && info.type != ValueType::VALUE_TYPE_EXPOSURE_MODE &&
      (!request(UVC_HOST_REQ_GET_MIN, &min) || !request(UVC_HOST_REQ_GET_MAX, &max) || max <= min))
    return;
  // For the exposure mode this is the set of modes that the camera has
  if (info.type != ValueType::VALUE_TYPE_INDEX)
    request(UVC_HOST_REQ_GET_RES, &step);

  int32_t raw = 0;
  if (write) {
    const float value = this->wanted_values_[control].load();
    switch (info.type) {
      case ValueType::VALUE_TYPE_PERCENT:
        raw = min + lroundf(value * static_cast<float>(max - min) / 100.0f);
        break;
      case ValueType::VALUE_TYPE_MILLISECONDS:
        raw = lroundf(value * 10.0f);
        break;
      case ValueType::VALUE_TYPE_EXPOSURE_MODE:
        if (value != 0.0f) {
          raw = (step & EXPOSURE_MODE_AUTO) != 0 ? EXPOSURE_MODE_AUTO : EXPOSURE_MODE_APERTURE_PRIORITY;
        } else {
          raw = (step & EXPOSURE_MODE_MANUAL) != 0 ? EXPOSURE_MODE_MANUAL : EXPOSURE_MODE_SHUTTER_PRIORITY;
        }
        break;
      default:
        raw = lroundf(value);
        break;
    }
    if (max > min) {
      raw = std::clamp(raw, min, max);
      if (step > 1)
        raw = min + (raw - min) / step * step;
    }
    uint8_t data[4];
    for (uint8_t i = 0; i < sizeof(data); i++)
      data[i] = static_cast<uint32_t>(raw) >> (8 * i);
    const esp_err_t err =
        uvc_host_stream_unit_ctrl(this->stream_, unit, info.selector, UVC_HOST_REQ_SET_CUR, data, info.length);
    // A camera refuses a value while the automatic mode for it is on
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "%s: the camera refused the value: %s", LOG_STR_ARG(control_name(control)), esp_err_to_name(err));
    }
  }
  if (!request(UVC_HOST_REQ_GET_CUR, &raw))
    return;
  ESP_LOGD(TAG, "%s: %" PRId32 " (%" PRId32 " to %" PRId32 ")", LOG_STR_ARG(control_name(control)), raw, min, max);
  float value = raw;
  if (info.type == ValueType::VALUE_TYPE_PERCENT) {
    value = roundf(100.0f * static_cast<float>(raw - min) / static_cast<float>(max - min));
  } else if (info.type == ValueType::VALUE_TYPE_MILLISECONDS) {
    value /= 10.0f;
  } else if (info.type == ValueType::VALUE_TYPE_EXPOSURE_MODE) {
    value = (raw & (EXPOSURE_MODE_AUTO | EXPOSURE_MODE_APERTURE_PRIORITY)) != 0;
  }
  this->current_values_[control].store(value);
  this->to_publish_ |= 1U << control;
  App.wake_loop_threadsafe();
}

void UVCCamera::set_control(Control control, float value) {
  this->wanted_values_[control].store(value);
  this->wanted_ |= 1U << control;
  this->changed_ |= 1U << control;
  xTaskNotifyGive(this->worker_.get_handle());
}

void UVCCamera::publish_controls_() {
  uint32_t to_publish = this->to_publish_.exchange(0);
  for (uint8_t i = 0; to_publish != 0; i++, to_publish >>= 1) {
    if ((to_publish & 1) == 0)
      continue;
    const float value = this->current_values_[i].load();
#ifdef USE_NUMBER
    if (i < CONTROL_FIRST_SWITCH && this->control_numbers_[i] != nullptr)
      this->control_numbers_[i]->publish_state(value);
#endif
#ifdef USE_SWITCH
    if (i >= CONTROL_FIRST_SWITCH && i < CONTROL_POWER_LINE_FREQUENCY &&
        this->control_switches_[i - CONTROL_FIRST_SWITCH] != nullptr)
      this->control_switches_[i - CONTROL_FIRST_SWITCH]->publish_state(value != 0.0f);
#endif
#ifdef USE_SELECT
    if (i == CONTROL_POWER_LINE_FREQUENCY && this->power_line_frequency_select_ != nullptr)
      this->power_line_frequency_select_->publish_state(static_cast<size_t>(value));
#endif
  }
}

}  // namespace esphome::usb_uvc

#endif
