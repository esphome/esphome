#include "vbus_binary_sensor.h"
#include "esphome/core/log.h"

namespace esphome::vbus {

ESPHOME_LOG_TAG(TAG, "vbus.binary_sensor");

template<> void DeltaSolBSensor::dump_child_config() {
  ESP_LOGCONFIG(TAG, "%s:", LOG_STR_ARG(this->model_));
  for (const Field &field : this->fields_) {
    LOG_BINARY_SENSOR("  ", "-", field.entity);
  }
}

template<> void DeltaSolBSensor::publish_field_(const Field &field, const std::vector<uint8_t> &message) {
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
