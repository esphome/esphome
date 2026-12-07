#pragma once

#include "../vbus.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/core/log.h"

namespace esphome::vbus {

// Every supported model reports the four sensor failure flags as one bitmask byte with the same
// bit order; only the offset of that byte within the payload differs per model. Models with more
// flags derive from this class.
class DeltaSolBSensor : public VBusListener {
 public:
  DeltaSolBSensor(const LogString *model, uint8_t errors_offset) : model_(model), errors_offset_(errors_offset) {}
  void dump_child_config() override;
  SUB_BINARY_SENSOR(sensor1_error)
  SUB_BINARY_SENSOR(sensor2_error)
  SUB_BINARY_SENSOR(sensor3_error)
  SUB_BINARY_SENSOR(sensor4_error)

 protected:
  const LogString *model_;
  uint8_t errors_offset_;

  void publish_sensor_errors_(const std::vector<uint8_t> &message);
  void handle_message(const std::vector<uint8_t> &message) override {
    if (this->check_payload_size_(message.size(), this->errors_offset_ + 1))
      this->publish_sensor_errors_(message);
  }
};

class DeltaSolBSPlusBSensor final : public DeltaSolBSensor {
 public:
  using DeltaSolBSensor::DeltaSolBSensor;
  void dump_child_config() override;
  SUB_BINARY_SENSOR(relay1)
  SUB_BINARY_SENSOR(relay2)
  SUB_BINARY_SENSOR(collector_max)
  SUB_BINARY_SENSOR(collector_min)
  SUB_BINARY_SENSOR(collector_frost)
  SUB_BINARY_SENSOR(tube_collector)
  SUB_BINARY_SENSOR(recooling)
  SUB_BINARY_SENSOR(hqm)

 protected:
  void handle_message(const std::vector<uint8_t> &message) override;
};

class DeltaSolBS2009BSensor final : public DeltaSolBSensor {
 public:
  using DeltaSolBSensor::DeltaSolBSensor;
  void dump_child_config() override;
  SUB_BINARY_SENSOR(frost_protection_active)

 protected:
  void handle_message(const std::vector<uint8_t> &message) override;
};

using VBusCustomSubBSensor = VBusCustomSubEntity<binary_sensor::BinarySensor, bool>;
using VBusCustomBSensor = VBusCustomListener<VBusCustomSubBSensor>;
template<> void VBusCustomBSensor::dump_child_config();

}  // namespace esphome::vbus
