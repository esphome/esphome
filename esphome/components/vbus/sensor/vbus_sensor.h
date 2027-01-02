#pragma once

#include "../vbus.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/log.h"

namespace esphome::vbus {

// Values shared by most DeltaSol controllers. A model only wires up the fields it actually has;
// the rest stay null and are skipped when publishing and logging.
class DeltaSolSensorBase : public VBusListener {
 public:
  SUB_SENSORS((temperature_1, "Temperature 1"), (temperature_2, "Temperature 2"), (temperature_3, "Temperature 3"),
              (temperature_4, "Temperature 4"), (pump_speed_1, "Pump Speed 1"), (pump_speed_2, "Pump Speed 2"),
              (operating_hours_1, "Operating Hours 1"), (operating_hours_2, "Operating Hours 2"),
              (heat_quantity, "Heat Quantity"), (time, "System Time"), (version, "FW Version"))

 protected:
  void dump_sensors_(const LogString *model);
  // Every model reports temperatures 1 to 4 as the first four words of the payload.
  void publish_temperatures_(const std::vector<uint8_t> &message);
};

class DeltaSolBSPlusSensor final : public DeltaSolSensorBase {
 public:
  void dump_child_config() override { this->dump_sensors_(LOG_STR("Deltasol BS Plus")); }

 protected:
  void handle_message(const std::vector<uint8_t> &message) override;
};

class DeltaSolBS2009Sensor final : public DeltaSolSensorBase {
 public:
  void dump_child_config() override { this->dump_sensors_(LOG_STR("Deltasol BS 2009")); }

 protected:
  void handle_message(const std::vector<uint8_t> &message) override;
};

class DeltaSolCSensor final : public DeltaSolSensorBase {
 public:
  void dump_child_config() override { this->dump_sensors_(LOG_STR("Deltasol C")); }

 protected:
  void handle_message(const std::vector<uint8_t> &message) override;
};

class DeltaSolCS2Sensor final : public DeltaSolSensorBase {
 public:
  void dump_child_config() override;
  // Single relay model: its pump and hour counter have no number.
  SUB_SENSORS((pump_speed, "Pump Speed"), (operating_hours, "Operating Hours"))

 protected:
  void handle_message(const std::vector<uint8_t> &message) override;
};

class DeltaSolCS4Sensor : public DeltaSolSensorBase {
 public:
  void dump_child_config() override { this->dump_cs4_sensors_(LOG_STR("Deltasol CS4")); }
  // Only the CS4 family has these fields.
  SUB_SENSORS((temperature_5, "Temperature 5"), (flow_rate, "Flow Rate"))

 protected:
  void dump_cs4_sensors_(const LogString *model);
  void handle_message(const std::vector<uint8_t> &message) override;
};

// The CS Plus reports the same payload layout as the CS4.
class DeltaSolCSPlusSensor final : public DeltaSolCS4Sensor {
 public:
  void dump_child_config() override { this->dump_cs4_sensors_(LOG_STR("Deltasol CS Plus")); }
};

class DeltaSolBS2Sensor final : public DeltaSolSensorBase {
 public:
  void dump_child_config() override { this->dump_sensors_(LOG_STR("DeltaSol BS/2 (DrainBack)")); }

 protected:
  void handle_message(const std::vector<uint8_t> &message) override;
};

using VBusCustomSubSensor = VBusCustomSubEntity<sensor::Sensor, float>;
using VBusCustomSensor = VBusCustomListener<VBusCustomSubSensor>;
template<> void VBusCustomSensor::dump_child_config();

}  // namespace esphome::vbus
