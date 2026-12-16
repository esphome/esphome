#pragma once

#ifdef USE_ESP32

#include "esphome/components/esp32_camera/esp32_camera.h"
#include "esphome/components/number/number.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

namespace esphome::esp32_camera {

enum class ESP32CameraNumberType : uint8_t {
  CONTRAST,
  BRIGHTNESS,
  SATURATION,
  AE_LEVEL,
  AEC_VALUE,
  AGC_VALUE,
  JPEG_QUALITY,
};

class ESP32CameraNumber final : public number::Number, public Component, public Parented<ESP32Camera> {
 public:
  void set_type(ESP32CameraNumberType type) { this->type_ = type; }
  void setup() override;
  void dump_config() override;
  // After the camera, which is at DATA
  float get_setup_priority() const override { return setup_priority::PROCESSOR; }

 protected:
  void control(float value) override;

  ESP32CameraNumberType type_{};
};

}  // namespace esphome::esp32_camera

#endif
