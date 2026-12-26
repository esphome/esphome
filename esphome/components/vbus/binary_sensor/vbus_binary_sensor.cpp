#include "vbus_binary_sensor.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::vbus {

ESPHOME_LOG_TAG(TAG, "vbus.binary_sensor");

void DeltaSolBSensor::dump_sensor_errors_() {
  LOG_BINARY_SENSOR("  ", "Sensor 1 Error", this->sensor1_error_binary_sensor_);
  LOG_BINARY_SENSOR("  ", "Sensor 2 Error", this->sensor2_error_binary_sensor_);
  LOG_BINARY_SENSOR("  ", "Sensor 3 Error", this->sensor3_error_binary_sensor_);
  LOG_BINARY_SENSOR("  ", "Sensor 4 Error", this->sensor4_error_binary_sensor_);
}

void DeltaSolBSensor::publish_sensor_errors_(uint8_t flags) {
  PUBLISH_STATE(this->sensor1_error_binary_sensor_, flags & 1);
  PUBLISH_STATE(this->sensor2_error_binary_sensor_, flags & 2);
  PUBLISH_STATE(this->sensor3_error_binary_sensor_, flags & 4);
  PUBLISH_STATE(this->sensor4_error_binary_sensor_, flags & 8);
}

void DeltaSolBSPlusBSensor::dump_child_config() {
  ESP_LOGCONFIG(TAG, "Deltasol BS Plus:");
  LOG_BINARY_SENSOR("  ", "Relay 1 On", this->relay1_binary_sensor_);
  LOG_BINARY_SENSOR("  ", "Relay 2 On", this->relay2_binary_sensor_);
  this->dump_sensor_errors_();
  LOG_BINARY_SENSOR("  ", "Option Collector Max", this->collector_max_binary_sensor_);
  LOG_BINARY_SENSOR("  ", "Option Collector Min", this->collector_min_binary_sensor_);
  LOG_BINARY_SENSOR("  ", "Option Collector Frost", this->collector_frost_binary_sensor_);
  LOG_BINARY_SENSOR("  ", "Option Tube Collector", this->tube_collector_binary_sensor_);
  LOG_BINARY_SENSOR("  ", "Option Recooling", this->recooling_binary_sensor_);
  LOG_BINARY_SENSOR("  ", "Option Heat Quantity Measurement", this->hqm_binary_sensor_);
}

void DeltaSolBSPlusBSensor::handle_message(std::vector<uint8_t> &message) {
  PUBLISH_STATE(this->relay1_binary_sensor_, message[10] & 1);
  PUBLISH_STATE(this->relay2_binary_sensor_, message[10] & 2);
  this->publish_sensor_errors_(message[11]);
  PUBLISH_STATE(this->collector_max_binary_sensor_, message[15] & 1);
  PUBLISH_STATE(this->collector_min_binary_sensor_, message[15] & 2);
  PUBLISH_STATE(this->collector_frost_binary_sensor_, message[15] & 4);
  PUBLISH_STATE(this->tube_collector_binary_sensor_, message[15] & 8);
  PUBLISH_STATE(this->recooling_binary_sensor_, message[15] & 0x10);
  PUBLISH_STATE(this->hqm_binary_sensor_, message[15] & 0x20);
}

void DeltaSolBS2009BSensor::dump_child_config() {
  ESP_LOGCONFIG(TAG, "Deltasol BS 2009:");
  this->dump_sensor_errors_();
  LOG_BINARY_SENSOR("  ", "Frost Protection Active", this->frost_protection_active_binary_sensor_);
}

void DeltaSolBS2009BSensor::handle_message(std::vector<uint8_t> &message) {
  this->publish_sensor_errors_(message[20]);
  PUBLISH_STATE(this->frost_protection_active_binary_sensor_, message[25] & 1);
}

void DeltaSolCBSensor::dump_child_config() {
  ESP_LOGCONFIG(TAG, "Deltasol C:");
  this->dump_sensor_errors_();
}

void DeltaSolCBSensor::handle_message(std::vector<uint8_t> &message) { this->publish_sensor_errors_(message[10]); }

void DeltaSolCS2BSensor::dump_child_config() {
  ESP_LOGCONFIG(TAG, "Deltasol CS2:");
  this->dump_sensor_errors_();
}

void DeltaSolCS2BSensor::handle_message(std::vector<uint8_t> &message) { this->publish_sensor_errors_(message[18]); }

void DeltaSolCS4BSensor::dump_child_config() {
  ESP_LOGCONFIG(TAG, "Deltasol CS4:");
  this->dump_sensor_errors_();
}

void DeltaSolCS4BSensor::handle_message(std::vector<uint8_t> &message) { this->publish_sensor_errors_(message[20]); }

void DeltaSolCSPlusBSensor::dump_child_config() {
  ESP_LOGCONFIG(TAG, "Deltasol CS Plus:");
  this->dump_sensor_errors_();
}

void DeltaSolCSPlusBSensor::handle_message(std::vector<uint8_t> &message) {
  if (message.size() <= 20)
    return;
  this->publish_sensor_errors_(message[20]);
}

void DeltaSolBS2BSensor::dump_child_config() {
  ESP_LOGCONFIG(TAG, "DeltaSol BS/2 (DrainBack):");
  this->dump_sensor_errors_();
}

void DeltaSolBS2BSensor::handle_message(std::vector<uint8_t> &message) { this->publish_sensor_errors_(message[10]); }

void VBusCustomBSensor::dump_child_config() {
  ESP_LOGCONFIG(TAG, "VBus Custom Binary Sensor:");
  if (this->source_ == 0xffff) {
    ESP_LOGCONFIG(TAG, "  Source address: ANY");
  } else {
    ESP_LOGCONFIG(TAG, "  Source address: 0x%04x", this->source_);
  }
  if (this->dest_ == 0xffff) {
    ESP_LOGCONFIG(TAG, "  Dest address: ANY");
  } else {
    ESP_LOGCONFIG(TAG, "  Dest address: 0x%04x", this->dest_);
  }
  if (this->command_ == 0xffff) {
    ESP_LOGCONFIG(TAG, "  Command: ANY");
  } else {
    ESP_LOGCONFIG(TAG, "  Command: 0x%04x", this->command_);
  }
  ESP_LOGCONFIG(TAG, "  Binary Sensors:");
  for (VBusCustomSubBSensor *bsensor : this->bsensors_) {
    LOG_BINARY_SENSOR("  ", "-", bsensor);
  }
}

void VBusCustomBSensor::handle_message(std::vector<uint8_t> &message) {
  for (VBusCustomSubBSensor *bsensor : this->bsensors_)
    bsensor->parse_message(message);
}

void VBusCustomSubBSensor::parse_message(std::vector<uint8_t> &message) {
  this->publish_state(this->message_parser_(message));
}

}  // namespace esphome::vbus
