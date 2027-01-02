#include "vbus_sensor.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::vbus {

ESPHOME_LOG_TAG(TAG, "vbus.sensor");

static inline uint16_t get_u16(const uint8_t *data) { return encode_value_le<uint16_t>(data); }

template<> void DeltaSolSensor::dump_child_config() {
  ESP_LOGCONFIG(TAG, "%s:", LOG_STR_ARG(this->model_));
  for (size_t i = 0; i < this->field_count_; i++) {
    const auto &field = progmem_load(&this->fields_[i]);
    LOG_SENSOR("  ", "-", field.entity);
  }
}

template<> void DeltaSolSensor::publish_field_(const Field &stored, const std::vector<uint8_t> &message) {
  const auto &field = progmem_load(&stored);
  const uint8_t *data = &message[field.offset];
  float value = NAN;
  switch (field.format) {
    case SensorFormat::SENSOR_FORMAT_U8:
      value = data[0];
      break;
    case SensorFormat::SENSOR_FORMAT_U16:
      value = get_u16(data);
      break;
    case SensorFormat::SENSOR_FORMAT_I16_TENTHS:
      value = encode_value_le<int16_t>(data) * 0.1f;
      break;
    case SensorFormat::SENSOR_FORMAT_U16_HUNDREDTHS:
      value = get_u16(data) * 0.01f;
      break;
    case SensorFormat::SENSOR_FORMAT_WH_KWH_MWH:
      value = get_u16(data) + get_u16(data + 2) * 1000.0f + get_u16(data + 4) * 1000000.0f;
      break;
    case SensorFormat::SENSOR_FORMAT_WH_KWH:
      value = get_u16(data) + get_u16(data + 2) * 1000.0f;
      break;
    case SensorFormat::SENSOR_FORMAT_U32:
      value = encode_value_le<uint32_t>(data);
      break;
  }
  field.entity->publish_state(value);
}

template<> void VBusCustomSensor::dump_child_config() {
  ESP_LOGCONFIG(TAG, "VBus Custom Sensor:");
  this->dump_filter_();
  ESP_LOGCONFIG(TAG, "  Sensors:");
  for (VBusCustomSubSensor *sensor : this->entities_) {
    LOG_SENSOR("  ", "-", sensor);
  }
}

}  // namespace esphome::vbus
