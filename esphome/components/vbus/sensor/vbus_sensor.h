#pragma once

#include "../vbus.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/log.h"

namespace esphome::vbus {

// Values shared by most DeltaSol controllers. A model only wires up the fields it actually has;
// the rest stay null and are skipped when publishing and logging.
class DeltaSolSensorBase : public VBusListener {
 public:
  SUB_SENSOR(temperature_1)
  SUB_SENSOR(temperature_2)
  SUB_SENSOR(temperature_3)
  SUB_SENSOR(temperature_4)
  SUB_SENSOR(pump_speed_1)
  SUB_SENSOR(pump_speed_2)
  SUB_SENSOR(operating_hours_1)
  SUB_SENSOR(operating_hours_2)
  // Single relay models (CS2) use the unnumbered names of the first pump / hour counter.
  void set_pump_speed_sensor(sensor::Sensor *sensor) { this->pump_speed_1_sensor_ = sensor; }
  void set_operating_hours_sensor(sensor::Sensor *sensor) { this->operating_hours_1_sensor_ = sensor; }
  SUB_SENSOR(heat_quantity)
  SUB_SENSOR(time)
  SUB_SENSOR(version)

 protected:
  // Single relay models label the first pump / hour counter without a number, matching their config keys.
  void dump_sensors_(const LogString *model, bool single_relay = false);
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
  void dump_child_config() override { this->dump_sensors_(LOG_STR("Deltasol CS2"), true); }

 protected:
  void handle_message(const std::vector<uint8_t> &message) override;
};

class DeltaSolCS4Sensor : public DeltaSolSensorBase {
 public:
  void dump_child_config() override { this->dump_cs4_sensors_(LOG_STR("Deltasol CS4")); }
  // Only the CS4 family has these fields.
  SUB_SENSOR(temperature_5)
  SUB_SENSOR(flow_rate)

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

class VBusCustomSubSensor;

class VBusCustomSensor final : public VBusListener {
 public:
  void dump_child_config() override;
  void set_sensors(std::vector<VBusCustomSubSensor *> sensors) { this->sensors_ = std::move(sensors); }

 protected:
  std::vector<VBusCustomSubSensor *> sensors_;
  void handle_message(const std::vector<uint8_t> &message) override;
};

class VBusCustomSubSensor final : public sensor::Sensor {
 public:
  using message_parser_t = float (*)(std::vector<uint8_t>);
  void set_message_parser(message_parser_t parser) { this->message_parser_ = parser; }
  void parse_message(const std::vector<uint8_t> &message);

 protected:
  message_parser_t message_parser_{nullptr};
};

}  // namespace esphome::vbus
