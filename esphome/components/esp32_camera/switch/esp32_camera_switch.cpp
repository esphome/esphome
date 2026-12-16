#include "esp32_camera_switch.h"

#if defined(USE_ESP32) && defined(USE_ESP32_CAMERA) && defined(USE_SWITCH)

#include "esphome/core/log.h"

namespace esphome::esp32_camera {

ESPHOME_LOG_TAG(TAG, "esp32_camera.switch");

void ESP32CameraSwitch::setup() {
  if (const auto restored = this->get_initial_write_state(); restored.has_value()) {
    this->write_state(*restored);
    return;
  }
  bool state = false;
  switch (this->type_) {
    case ESP32CameraSwitchType::VERTICAL_FLIP:
      state = this->parent_->get_vertical_flip();
      break;
    case ESP32CameraSwitchType::HORIZONTAL_MIRROR:
      state = this->parent_->get_horizontal_mirror();
      break;
    case ESP32CameraSwitchType::AEC2:
      state = this->parent_->get_aec2();
      break;
    case ESP32CameraSwitchType::TEST_PATTERN:
      state = this->parent_->get_test_pattern();
      break;
  }
  this->publish_state(state);
}

void ESP32CameraSwitch::dump_config() { LOG_SWITCH("", "ESP32 Camera Switch", this); }

void ESP32CameraSwitch::write_state(bool state) {
  switch (this->type_) {
    case ESP32CameraSwitchType::VERTICAL_FLIP:
      this->parent_->set_vertical_flip(state);
      break;
    case ESP32CameraSwitchType::HORIZONTAL_MIRROR:
      this->parent_->set_horizontal_mirror(state);
      break;
    case ESP32CameraSwitchType::AEC2:
      this->parent_->set_aec2(state);
      break;
    case ESP32CameraSwitchType::TEST_PATTERN:
      this->parent_->set_test_pattern(state);
      break;
  }
  this->parent_->update_camera_parameters();
  this->publish_state(state);
}

}  // namespace esphome::esp32_camera

#endif  // USE_ESP32 && USE_ESP32_CAMERA && USE_SWITCH
