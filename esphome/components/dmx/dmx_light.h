#pragma once

#include "esphome/core/defines.h"

#ifdef USE_LIGHT

#include <cstdint>

#include "esphome/components/light/light_output.h"

namespace esphome::dmx {

class DMXComponent;

enum class DMXLightType : uint8_t {
  DMX_LIGHT_TYPE_DIMMER,
  DMX_LIGHT_TYPE_RGB,
  DMX_LIGHT_TYPE_RGBW,
};

class DMXLightOutput : public light::LightOutput {
 public:
  void set_parent(DMXComponent *parent) { this->parent_ = parent; }
  void set_first_channel(uint16_t channel) { this->first_channel_ = channel; }
  void set_light_type(DMXLightType type) { this->light_type_ = type; }

  light::LightTraits get_traits() override;
  void write_state(light::LightState *state) override;

 protected:
  DMXComponent *parent_{nullptr};
  uint16_t first_channel_{1};
  DMXLightType light_type_{DMXLightType::DMX_LIGHT_TYPE_DIMMER};
};

}  // namespace esphome::dmx

#endif  // USE_LIGHT
