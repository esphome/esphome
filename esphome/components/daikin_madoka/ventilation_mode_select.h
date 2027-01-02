#pragma once

#ifdef USE_ESP32

#include "esphome/core/defines.h"

#ifdef USE_SELECT

#include "esphome/components/select/select.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include "daikin_madoka.h"

namespace esphome::daikin_madoka {

/// Ventilation mode of a VMC controlled through a Madoka: auto, heat recovery or bypass.
class VentilationModeSelect : public select::Select, public Component, public Parented<DaikinMadoka> {
 public:
  void setup() override;
  void dump_config() override;

 protected:
  void control(const std::string &value) override;
};

}  // namespace esphome::daikin_madoka

#endif  // USE_SELECT
#endif  // USE_ESP32
