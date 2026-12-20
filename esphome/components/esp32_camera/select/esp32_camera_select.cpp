#include "esp32_camera_select.h"

#if defined(USE_ESP32) && defined(USE_ESP32_CAMERA) && defined(USE_SELECT)

#include "esphome/core/log.h"

namespace esphome::esp32_camera {

ESPHOME_LOG_TAG(TAG, "esp32_camera.select");

void ESP32CameraSelect::setup() {
  size_t index = 0;
  switch (this->type_) {
    case ESP32CameraSelectType::SPECIAL_EFFECT:
      index = this->parent_->get_special_effect();
      break;
    case ESP32CameraSelectType::WB_MODE:
      index = this->parent_->get_wb_mode();
      break;
    case ESP32CameraSelectType::AEC_MODE:
      index = this->parent_->get_aec_mode();
      break;
    case ESP32CameraSelectType::AGC_MODE:
      index = this->parent_->get_agc_mode();
      break;
    case ESP32CameraSelectType::AGC_GAIN_CEILING:
      index = this->parent_->get_agc_gain_ceiling();
      break;
    case ESP32CameraSelectType::RESOLUTION:
      index = this->parent_->get_active_frame_size();
      break;
  }
  this->publish_state(index);
  // Only the resolution can differ from what was set, so only its select keeps watching the camera
  if (this->type_ != ESP32CameraSelectType::RESOLUTION)
    this->disable_loop();
}

void ESP32CameraSelect::loop() {
  // A restart for a new resolution ends some time after the request, and the sensor may run at a smaller size
  const size_t active = this->parent_->get_active_frame_size();
  const auto shown = this->active_index();
  if (!shown.has_value() || *shown != active)
    this->publish_state(active);
}

void ESP32CameraSelect::dump_config() { LOG_SELECT("", "ESP32 Camera Select", this); }

void ESP32CameraSelect::control(size_t index) {
  switch (this->type_) {
    case ESP32CameraSelectType::SPECIAL_EFFECT:
      this->parent_->set_special_effect(static_cast<ESP32SpecialEffect>(index));
      break;
    case ESP32CameraSelectType::WB_MODE:
      this->parent_->set_wb_mode(static_cast<ESP32WhiteBalanceMode>(index));
      break;
    case ESP32CameraSelectType::AEC_MODE:
      this->parent_->set_aec_mode(static_cast<ESP32GainControlMode>(index));
      break;
    case ESP32CameraSelectType::AGC_MODE:
      this->parent_->set_agc_mode(static_cast<ESP32GainControlMode>(index));
      break;
    case ESP32CameraSelectType::AGC_GAIN_CEILING:
      this->parent_->set_agc_gain_ceiling(static_cast<ESP32AgcGainCeiling>(index));
      break;
    case ESP32CameraSelectType::RESOLUTION:
      this->parent_->set_frame_size(static_cast<ESP32CameraFrameSize>(index));
      break;
  }
  this->parent_->update_camera_parameters();
  // The resolution is published by loop() once the driver runs at it, which may be a smaller size
  if (this->type_ != ESP32CameraSelectType::RESOLUTION)
    this->publish_state(index);
}

}  // namespace esphome::esp32_camera

#endif  // USE_ESP32 && USE_ESP32_CAMERA && USE_SELECT
