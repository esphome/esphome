#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"

namespace esphome::runtime_entity {

class RuntimeSensor final : public sensor::Sensor, public Component {
 public:
  void configure(const char *name) { this->configure_entity_(name, 0, 0); }
#ifdef USE_DEVICES
  void set_device(Device *device) { this->set_device_(device); }
#endif
  void setup() override {
    if (this->name_equals(StringRef("")))
      this->configure("Named In Setup");
    if (this->name_equals(StringRef("First Name")))
      this->configure("Renamed In Setup");
  }
};

}  // namespace esphome::runtime_entity
