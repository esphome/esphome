#include "vbus_sensor.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::vbus {

ESPHOME_LOG_TAG(TAG, "vbus.sensor");

static inline uint16_t get_u16(const std::vector<uint8_t> &message, size_t start) {
  return encode_value_le<uint16_t>(&message[start]);
}

static inline int16_t get_i16(const std::vector<uint8_t> &message, size_t start) {
  return encode_value_le<int16_t>(&message[start]);
}

// Heat quantity is reported either as three words (Wh, kWh, MWh) or as one 32 bit Wh counter.
static inline float get_heat_quantity(const std::vector<uint8_t> &message, size_t start) {
  return get_u16(message, start) + get_u16(message, start + 2) * 1000.0f + get_u16(message, start + 4) * 1000000.0f;
}

// See get_heat_quantity() above for the two encodings this component reads.
static inline float get_heat_quantity32(const std::vector<uint8_t> &message, size_t start) {
  return (static_cast<uint32_t>(get_u16(message, start + 2)) << 16) | get_u16(message, start);
}

void DeltaSolSensorBase::dump_sensors_(const LogString *model, bool single_relay) {
  ESP_LOGCONFIG(TAG, "%s:", LOG_STR_ARG(model));
  LOG_SENSOR("  ", "Temperature 1", this->temperature_1_sensor_);
  LOG_SENSOR("  ", "Temperature 2", this->temperature_2_sensor_);
  LOG_SENSOR("  ", "Temperature 3", this->temperature_3_sensor_);
  LOG_SENSOR("  ", "Temperature 4", this->temperature_4_sensor_);
  if (single_relay) {
    LOG_SENSOR("  ", "Pump Speed", this->pump_speed_1_sensor_);
    LOG_SENSOR("  ", "Operating Hours", this->operating_hours_1_sensor_);
  } else {
    LOG_SENSOR("  ", "Pump Speed 1", this->pump_speed_1_sensor_);
    LOG_SENSOR("  ", "Pump Speed 2", this->pump_speed_2_sensor_);
    LOG_SENSOR("  ", "Operating Hours 1", this->operating_hours_1_sensor_);
    LOG_SENSOR("  ", "Operating Hours 2", this->operating_hours_2_sensor_);
  }
  LOG_SENSOR("  ", "Heat Quantity", this->heat_quantity_sensor_);
  LOG_SENSOR("  ", "System Time", this->time_sensor_);
  LOG_SENSOR("  ", "FW Version", this->version_sensor_);
}

void DeltaSolSensorBase::publish_temperatures_(const std::vector<uint8_t> &message) {
  PUBLISH_STATE(this->temperature_1_sensor_, get_i16(message, 0) * 0.1f);
  PUBLISH_STATE(this->temperature_2_sensor_, get_i16(message, 2) * 0.1f);
  PUBLISH_STATE(this->temperature_3_sensor_, get_i16(message, 4) * 0.1f);
  PUBLISH_STATE(this->temperature_4_sensor_, get_i16(message, 6) * 0.1f);
}

void DeltaSolCS4Sensor::dump_cs4_sensors_(const LogString *model) {
  this->dump_sensors_(model);
  LOG_SENSOR("  ", "Temperature 5", this->temperature_5_sensor_);
  LOG_SENSOR("  ", "Flow Rate", this->flow_rate_sensor_);
}

void DeltaSolBSPlusSensor::handle_message(const std::vector<uint8_t> &message) {
  if (!this->check_payload_size_(message.size(), 28))
    return;
  this->publish_temperatures_(message);
  PUBLISH_STATE(this->pump_speed_1_sensor_, message[8]);
  PUBLISH_STATE(this->pump_speed_2_sensor_, message[9]);
  PUBLISH_STATE(this->time_sensor_, get_u16(message, 12));
  PUBLISH_STATE(this->operating_hours_1_sensor_, get_u16(message, 16));
  PUBLISH_STATE(this->operating_hours_2_sensor_, get_u16(message, 18));
  PUBLISH_STATE(this->heat_quantity_sensor_, get_heat_quantity(message, 20));
  PUBLISH_STATE(this->version_sensor_, get_u16(message, 26) * 0.01f);
}

void DeltaSolBS2009Sensor::handle_message(const std::vector<uint8_t> &message) {
  if (!this->check_payload_size_(message.size(), 34))
    return;
  this->publish_temperatures_(message);
  PUBLISH_STATE(this->pump_speed_1_sensor_, message[8]);
  PUBLISH_STATE(this->operating_hours_1_sensor_, get_u16(message, 10));
  PUBLISH_STATE(this->pump_speed_2_sensor_, message[12]);
  PUBLISH_STATE(this->operating_hours_2_sensor_, get_u16(message, 18));
  PUBLISH_STATE(this->time_sensor_, get_u16(message, 22));
  PUBLISH_STATE(this->heat_quantity_sensor_, get_u16(message, 28) + get_u16(message, 30) * 1000.0f);
  PUBLISH_STATE(this->version_sensor_, get_u16(message, 32) * 0.01f);
}

void DeltaSolCSensor::handle_message(const std::vector<uint8_t> &message) {
  if (!this->check_payload_size_(message.size(), 24))
    return;
  this->publish_temperatures_(message);
  PUBLISH_STATE(this->pump_speed_1_sensor_, message[8]);
  PUBLISH_STATE(this->pump_speed_2_sensor_, message[9]);
  PUBLISH_STATE(this->operating_hours_1_sensor_, get_u16(message, 12));
  PUBLISH_STATE(this->operating_hours_2_sensor_, get_u16(message, 14));
  PUBLISH_STATE(this->heat_quantity_sensor_, get_heat_quantity(message, 16));
  PUBLISH_STATE(this->time_sensor_, get_u16(message, 22));
}

void DeltaSolCS2Sensor::handle_message(const std::vector<uint8_t> &message) {
  if (!this->check_payload_size_(message.size(), 30))
    return;
  this->publish_temperatures_(message);
  PUBLISH_STATE(this->pump_speed_1_sensor_, message[12]);
  PUBLISH_STATE(this->operating_hours_1_sensor_, get_u16(message, 14));
  PUBLISH_STATE(this->heat_quantity_sensor_, get_heat_quantity32(message, 24));
  PUBLISH_STATE(this->version_sensor_, get_u16(message, 28) * 0.01f);
}

void DeltaSolCS4Sensor::handle_message(const std::vector<uint8_t> &message) {
  if (!this->check_payload_size_(message.size(), 40))
    return;
  this->publish_temperatures_(message);
  PUBLISH_STATE(this->pump_speed_1_sensor_, message[8]);
  PUBLISH_STATE(this->operating_hours_1_sensor_, get_u16(message, 10));
  PUBLISH_STATE(this->pump_speed_2_sensor_, message[12]);
  PUBLISH_STATE(this->operating_hours_2_sensor_, get_u16(message, 14));
  PUBLISH_STATE(this->time_sensor_, get_u16(message, 22));
  PUBLISH_STATE(this->heat_quantity_sensor_, get_heat_quantity32(message, 28));
  PUBLISH_STATE(this->version_sensor_, get_u16(message, 32) * 0.01f);
  PUBLISH_STATE(this->temperature_5_sensor_, get_i16(message, 36) * 0.1f);
  PUBLISH_STATE(this->flow_rate_sensor_, get_u16(message, 38));
}

void DeltaSolBS2Sensor::handle_message(const std::vector<uint8_t> &message) {
  if (!this->check_payload_size_(message.size(), 26))
    return;
  this->publish_temperatures_(message);
  PUBLISH_STATE(this->pump_speed_1_sensor_, message[8]);
  PUBLISH_STATE(this->pump_speed_2_sensor_, message[9]);
  PUBLISH_STATE(this->operating_hours_1_sensor_, get_u16(message, 12));
  PUBLISH_STATE(this->operating_hours_2_sensor_, get_u16(message, 14));
  PUBLISH_STATE(this->heat_quantity_sensor_, get_heat_quantity(message, 16));
  PUBLISH_STATE(this->version_sensor_, get_u16(message, 24) * 0.01f);
}

void VBusCustomSensor::dump_child_config() {
  ESP_LOGCONFIG(TAG, "VBus Custom Sensor:");
  this->dump_filter_();
  ESP_LOGCONFIG(TAG, "  Sensors:");
  for (VBusCustomSubSensor *sensor : this->sensors_) {
    LOG_SENSOR("  ", "-", sensor);
  }
}

void VBusCustomSensor::handle_message(const std::vector<uint8_t> &message) {
  for (VBusCustomSubSensor *sensor : this->sensors_)
    sensor->parse_message(message);
}

void VBusCustomSubSensor::parse_message(const std::vector<uint8_t> &message) {
  this->publish_state(this->message_parser_(message));
}

}  // namespace esphome::vbus
