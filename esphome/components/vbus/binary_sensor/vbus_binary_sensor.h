#pragma once

#include "../vbus.h"
#include "esphome/components/binary_sensor/binary_sensor.h"

namespace esphome::vbus {

// Every binary sensor field is one bit of a payload byte; the format is the mask of that bit.
using DeltaSolBSensor = DeltaSolListener<binary_sensor::BinarySensor, uint8_t>;
template<> void DeltaSolBSensor::dump_child_config();
template<> void DeltaSolBSensor::publish_field_(const Field &stored, const std::vector<uint8_t> &message);

using VBusCustomSubBSensor = VBusCustomSubEntity<binary_sensor::BinarySensor, bool>;
using VBusCustomBSensor = VBusCustomListener<VBusCustomSubBSensor>;
template<> void VBusCustomBSensor::dump_child_config();

}  // namespace esphome::vbus
