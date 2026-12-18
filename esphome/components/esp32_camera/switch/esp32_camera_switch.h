#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32) && defined(USE_ESP32_CAMERA) && defined(USE_SWITCH)

#include "esphome/components/esp32_camera/esp32_camera.h"
#include "esphome/components/switch/switch.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

namespace esphome::esp32_camera {

enum class ESP32CameraSwitchType : uint8_t {
  VERTICAL_FLIP,
  HORIZONTAL_MIRROR,
  AEC2,
  TEST_PATTERN,
};

class ESP32CameraSwitch final : public switch_::Switch, public Component, public Parented<ESP32Camera> {
 public:
  void set_type(ESP32CameraSwitchType type) { this->type_ = type; }
  void setup() override;
  void dump_config() override;
  // After the camera, which is at DATA
  float get_setup_priority() const override { return setup_priority::PROCESSOR; }

 protected:
  void write_state(bool state) override;

  ESP32CameraSwitchType type_{};
};

}  // namespace esphome::esp32_camera

#endif  // USE_ESP32 && USE_ESP32_CAMERA && USE_SWITCH
