#pragma once

#include "../vbus.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::vbus {

// How a sensor field is stored in the payload; every word is little endian.
enum class SensorFormat : uint8_t {
  SENSOR_FORMAT_U8,              // one byte
  SENSOR_FORMAT_U16,             // one word
  SENSOR_FORMAT_I16_TENTHS,      // signed word in tenths (temperatures)
  SENSOR_FORMAT_U16_HUNDREDTHS,  // word in hundredths (firmware version)
  SENSOR_FORMAT_WH_KWH_MWH,      // three words: Wh, kWh and MWh
  SENSOR_FORMAT_WH_KWH,          // two words: Wh and kWh
  SENSOR_FORMAT_U32,             // one 32 bit counter, low word first
};

using DeltaSolSensor = DeltaSolListener<sensor::Sensor, SensorFormat>;
template<> void DeltaSolSensor::dump_child_config();
template<> void DeltaSolSensor::publish_field_(const Field &stored, const std::vector<uint8_t> &message);

using VBusCustomSubSensor = VBusCustomSubEntity<sensor::Sensor, float>;
using VBusCustomSensor = VBusCustomListener<VBusCustomSubSensor>;
template<> void VBusCustomSensor::dump_child_config();

}  // namespace esphome::vbus
