#include "vbus_binary_sensor.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::vbus {

ESPHOME_LOG_TAG(TAG, "vbus.binary_sensor");

template<> void DeltaSolBSensor::dump_child_config() {
  ESP_LOGCONFIG(TAG, "%s:", LOG_STR_ARG(this->model_));
  for (size_t i = 0; i < this->field_count_; i++) {
    const auto &field = progmem_load(&this->fields_[i]);
    LOG_BINARY_SENSOR("  ", "-", field.entity);
  }
}

template<> void DeltaSolBSensor::publish_field_(const Field &stored, const std::vector<uint8_t> &message) {
  const auto &field = progmem_load(&stored);
  field.entity->publish_state(message[field.offset] & field.format);
}

template<> void VBusCustomBSensor::dump_child_config() {
  ESP_LOGCONFIG(TAG, "VBus Custom Binary Sensor:");
  this->dump_filter_();
  ESP_LOGCONFIG(TAG, "  Binary Sensors:");
  for (VBusCustomSubBSensor *bsensor : this->entities_) {
    LOG_BINARY_SENSOR("  ", "-", bsensor);
  }
}

}  // namespace esphome::vbus
