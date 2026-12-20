#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32) && defined(USE_ESP32_CAMERA) && defined(USE_SELECT)

#include "esphome/components/esp32_camera/esp32_camera.h"
#include "esphome/components/select/select.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

namespace esphome::esp32_camera {

enum class ESP32CameraSelectType : uint8_t {
  SPECIAL_EFFECT,
  WB_MODE,
  AEC_MODE,
  AGC_MODE,
  AGC_GAIN_CEILING,
  RESOLUTION,
};

class ESP32CameraSelect final : public select::Select, public Component, public Parented<ESP32Camera> {
 public:
  void set_type(ESP32CameraSelectType type) { this->type_ = type; }
  void setup() override;
  void loop() override;
  void dump_config() override;
  // After the camera, which is at DATA
  float get_setup_priority() const override { return setup_priority::PROCESSOR; }

 protected:
  void control(size_t index) override;

  ESP32CameraSelectType type_{};
};

}  // namespace esphome::esp32_camera

#endif  // USE_ESP32 && USE_ESP32_CAMERA && USE_SELECT
