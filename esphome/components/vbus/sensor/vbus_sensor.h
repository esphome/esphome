#pragma once

#include "../vbus.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::vbus {

#define VBUS_DELTA_SOL_BS_PLUS_SUB_SENSORS(X) \
  X(temperature1, "Temperature 1") \
  X(temperature2, "Temperature 2") \
  X(temperature3, "Temperature 3") \
  X(temperature4, "Temperature 4") \
  X(pump_speed1, "Pump Speed 1") \
  X(pump_speed2, "Pump Speed 2") \
  X(operating_hours1, "Operating Hours 1") \
  X(operating_hours2, "Operating Hours 2") \
  X(heat_quantity, "Heat Quantity") \
  X(time, "System Time") \
  X(version, "FW Version")

class DeltaSolBSPlusSensor : public VBusListener {
 public:
  void dump_child_config() override;
  SUB_SENSORS(VBUS_DELTA_SOL_BS_PLUS_SUB_SENSORS)

 protected:
  void handle_message(std::vector<uint8_t> &message) override;
};

#define VBUS_DELTA_SOL_BS2009_SUB_SENSORS(X) \
  X(temperature1, "Temperature 1") \
  X(temperature2, "Temperature 2") \
  X(temperature3, "Temperature 3") \
  X(temperature4, "Temperature 4") \
  X(pump_speed1, "Pump Speed 1") \
  X(pump_speed2, "Pump Speed 2") \
  X(operating_hours1, "Operating Hours 1") \
  X(operating_hours2, "Operating Hours 2") \
  X(heat_quantity, "Heat Quantity") \
  X(time, "System Time") \
  X(version, "FW Version")

class DeltaSolBS2009Sensor : public VBusListener {
 public:
  void dump_child_config() override;
  SUB_SENSORS(VBUS_DELTA_SOL_BS2009_SUB_SENSORS)

 protected:
  void handle_message(std::vector<uint8_t> &message) override;
};

#define VBUS_DELTA_SOL_C_SUB_SENSORS(X) \
  X(temperature1, "Temperature 1") \
  X(temperature2, "Temperature 2") \
  X(temperature3, "Temperature 3") \
  X(temperature4, "Temperature 4") \
  X(pump_speed1, "Pump Speed 1") \
  X(pump_speed2, "Pump Speed 2") \
  X(operating_hours1, "Operating Hours 1") \
  X(operating_hours2, "Operating Hours 2") \
  X(heat_quantity, "Heat Quantity") \
  X(time, "System Time")

class DeltaSolCSensor : public VBusListener {
 public:
  void dump_child_config() override;
  SUB_SENSORS(VBUS_DELTA_SOL_C_SUB_SENSORS)

 protected:
  void handle_message(std::vector<uint8_t> &message) override;
};

#define VBUS_DELTA_SOL_CS2_SUB_SENSORS(X) \
  X(temperature1, "Temperature 1") \
  X(temperature2, "Temperature 2") \
  X(temperature3, "Temperature 3") \
  X(temperature4, "Temperature 4") \
  X(pump_speed, "Pump Speed") \
  X(operating_hours, "Operating Hours") \
  X(heat_quantity, "Heat Quantity") \
  X(version, "FW Version")

class DeltaSolCS2Sensor : public VBusListener {
 public:
  void dump_child_config() override;
  SUB_SENSORS(VBUS_DELTA_SOL_CS2_SUB_SENSORS)

 protected:
  void handle_message(std::vector<uint8_t> &message) override;
};

#define VBUS_DELTA_SOL_CS4_SUB_SENSORS(X) \
  X(temperature1, "Temperature 1") \
  X(temperature2, "Temperature 2") \
  X(temperature3, "Temperature 3") \
  X(temperature4, "Temperature 4") \
  X(temperature5, "Temperature 5") \
  X(pump_speed1, "Pump Speed 1") \
  X(pump_speed2, "Pump Speed 2") \
  X(operating_hours1, "Operating Hours 1") \
  X(operating_hours2, "Operating Hours 2") \
  X(heat_quantity, "Heat Quantity") \
  X(time, "System Time") \
  X(version, "FW Version") \
  X(flow_rate, "Flow Rate")

class DeltaSolCS4Sensor : public VBusListener {
 public:
  void dump_child_config() override;
  SUB_SENSORS(VBUS_DELTA_SOL_CS4_SUB_SENSORS)

 protected:
  void handle_message(std::vector<uint8_t> &message) override;
};

#define VBUS_DELTA_SOL_CS_PLUS_SUB_SENSORS(X) \
  X(temperature1, "Temperature 1") \
  X(temperature2, "Temperature 2") \
  X(temperature3, "Temperature 3") \
  X(temperature4, "Temperature 4") \
  X(temperature5, "Temperature 5") \
  X(pump_speed1, "Pump Speed 1") \
  X(pump_speed2, "Pump Speed 2") \
  X(operating_hours1, "Operating Hours 1") \
  X(operating_hours2, "Operating Hours 2") \
  X(heat_quantity, "Heat Quantity") \
  X(time, "System Time") \
  X(version, "FW Version") \
  X(flow_rate, "Flow Rate")

class DeltaSolCSPlusSensor : public VBusListener {
 public:
  void dump_child_config() override;
  SUB_SENSORS(VBUS_DELTA_SOL_CS_PLUS_SUB_SENSORS)

 protected:
  void handle_message(std::vector<uint8_t> &message) override;
};

#define VBUS_DELTA_SOL_BS2_SUB_SENSORS(X) \
  X(temperature1, "Temperature 1") \
  X(temperature2, "Temperature 2") \
  X(temperature3, "Temperature 3") \
  X(temperature4, "Temperature 4") \
  X(pump_speed1, "Pump Speed 1") \
  X(pump_speed2, "Pump Speed 2") \
  X(operating_hours1, "Operating Hours 1") \
  X(operating_hours2, "Operating Hours 2") \
  X(heat_quantity, "Heat Quantity") \
  X(version, "FW Version")

class DeltaSolBS2Sensor : public VBusListener {
 public:
  void dump_child_config() override;
  SUB_SENSORS(VBUS_DELTA_SOL_BS2_SUB_SENSORS)

 protected:
  void handle_message(std::vector<uint8_t> &message) override;
};

class VBusCustomSubSensor;

class VBusCustomSensor : public VBusListener {
 public:
  void dump_child_config() override;
  void set_sensors(std::vector<VBusCustomSubSensor *> sensors) { this->sensors_ = std::move(sensors); };

 protected:
  std::vector<VBusCustomSubSensor *> sensors_;
  void handle_message(std::vector<uint8_t> &message) override;
};

class VBusCustomSubSensor : public sensor::Sensor {
 public:
  using message_parser_t = float (*)(std::vector<uint8_t>);
  void set_message_parser(message_parser_t parser) { this->message_parser_ = parser; }
  void parse_message(std::vector<uint8_t> &message);

 protected:
  message_parser_t message_parser_{nullptr};
};

}  // namespace esphome::vbus
