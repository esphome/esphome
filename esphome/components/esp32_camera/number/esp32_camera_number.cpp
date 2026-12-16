#include "esp32_camera_number.h"

#if defined(USE_ESP32) && defined(USE_ESP32_CAMERA) && defined(USE_NUMBER)

#include "esphome/core/log.h"

namespace esphome::esp32_camera {

ESPHOME_LOG_TAG(TAG, "esp32_camera.number");

void ESP32CameraNumber::setup() {
  int value = 0;
  switch (this->type_) {
    case ESP32CameraNumberType::CONTRAST:
      value = this->parent_->get_contrast();
      break;
    case ESP32CameraNumberType::BRIGHTNESS:
      value = this->parent_->get_brightness();
      break;
    case ESP32CameraNumberType::SATURATION:
      value = this->parent_->get_saturation();
      break;
    case ESP32CameraNumberType::AE_LEVEL:
      value = this->parent_->get_ae_level();
      break;
    case ESP32CameraNumberType::AEC_VALUE:
      value = this->parent_->get_aec_value();
      break;
    case ESP32CameraNumberType::AGC_VALUE:
      value = this->parent_->get_agc_value();
      break;
    case ESP32CameraNumberType::JPEG_QUALITY:
      value = this->parent_->get_jpeg_quality();
      break;
  }
  // A JPEG quality of 0 stands for no conversion, there is no value to show
  if (this->type_ != ESP32CameraNumberType::JPEG_QUALITY || value != 0)
    this->publish_state(value);
}

void ESP32CameraNumber::dump_config() { LOG_NUMBER("", "ESP32 Camera Number", this); }

void ESP32CameraNumber::control(float value) {
  const int number = static_cast<int>(value);
  switch (this->type_) {
    case ESP32CameraNumberType::CONTRAST:
      this->parent_->set_contrast(number);
      break;
    case ESP32CameraNumberType::BRIGHTNESS:
      this->parent_->set_brightness(number);
      break;
    case ESP32CameraNumberType::SATURATION:
      this->parent_->set_saturation(number);
      break;
    case ESP32CameraNumberType::AE_LEVEL:
      this->parent_->set_ae_level(number);
      break;
    case ESP32CameraNumberType::AEC_VALUE:
      this->parent_->set_aec_value(number);
      break;
    case ESP32CameraNumberType::AGC_VALUE:
      this->parent_->set_agc_value(number);
      break;
    case ESP32CameraNumberType::JPEG_QUALITY:
      if (!this->parent_->set_jpeg_quality(number))
        return;
      break;
  }
  this->parent_->update_camera_parameters();
  this->publish_state(number);
}

}  // namespace esphome::esp32_camera

#endif  // USE_ESP32 && USE_ESP32_CAMERA && USE_NUMBER
