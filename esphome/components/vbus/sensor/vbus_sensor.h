#pragma once

#include "../vbus.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::vbus {

class DeltaSolBSPlusSensor : public VBusListener {
 public:
  void dump_child_config() override;
  SUB_SENSORS((temperature1, "Temperature 1"),          //
              (temperature2, "Temperature 2"),          //
              (temperature3, "Temperature 3"),          //
              (temperature4, "Temperature 4"),          //
              (pump_speed1, "Pump Speed 1"),            //
              (pump_speed2, "Pump Speed 2"),            //
              (operating_hours1, "Operating Hours 1"),  //
              (operating_hours2, "Operating Hours 2"),  //
              (heat_quantity, "Heat Quantity"),         //
              (time, "System Time"),                    //
              (version, "FW Version"))

 protected:
  void handle_message(std::vector<uint8_t> &message) override;
};

class DeltaSolBS2009Sensor : public VBusListener {
 public:
  void dump_child_config() override;
  SUB_SENSORS((temperature1, "Temperature 1"),          //
              (temperature2, "Temperature 2"),          //
              (temperature3, "Temperature 3"),          //
              (temperature4, "Temperature 4"),          //
              (pump_speed1, "Pump Speed 1"),            //
              (pump_speed2, "Pump Speed 2"),            //
              (operating_hours1, "Operating Hours 1"),  //
              (operating_hours2, "Operating Hours 2"),  //
              (heat_quantity, "Heat Quantity"),         //
              (time, "System Time"),                    //
              (version, "FW Version"))

 protected:
  void handle_message(std::vector<uint8_t> &message) override;
};

class DeltaSolCSensor : public VBusListener {
 public:
  void dump_child_config() override;
  SUB_SENSORS((temperature1, "Temperature 1"),          //
              (temperature2, "Temperature 2"),          //
              (temperature3, "Temperature 3"),          //
              (temperature4, "Temperature 4"),          //
              (pump_speed1, "Pump Speed 1"),            //
              (pump_speed2, "Pump Speed 2"),            //
              (operating_hours1, "Operating Hours 1"),  //
              (operating_hours2, "Operating Hours 2"),  //
              (heat_quantity, "Heat Quantity"),         //
              (time, "System Time"))

 protected:
  void handle_message(std::vector<uint8_t> &message) override;
};

class DeltaSolCS2Sensor : public VBusListener {
 public:
  void dump_child_config() override;
  SUB_SENSORS((temperature1, "Temperature 1"),       //
              (temperature2, "Temperature 2"),       //
              (temperature3, "Temperature 3"),       //
              (temperature4, "Temperature 4"),       //
              (pump_speed, "Pump Speed"),            //
              (operating_hours, "Operating Hours"),  //
              (heat_quantity, "Heat Quantity"),      //
              (version, "FW Version"))

 protected:
  void handle_message(std::vector<uint8_t> &message) override;
};

class DeltaSolCS4Sensor : public VBusListener {
 public:
  void dump_child_config() override;
  SUB_SENSORS((temperature1, "Temperature 1"),          //
              (temperature2, "Temperature 2"),          //
              (temperature3, "Temperature 3"),          //
              (temperature4, "Temperature 4"),          //
              (temperature5, "Temperature 5"),          //
              (pump_speed1, "Pump Speed 1"),            //
              (pump_speed2, "Pump Speed 2"),            //
              (operating_hours1, "Operating Hours 1"),  //
              (operating_hours2, "Operating Hours 2"),  //
              (heat_quantity, "Heat Quantity"),         //
              (time, "System Time"),                    //
              (version, "FW Version"),                  //
              (flow_rate, "Flow Rate"))

 protected:
  void handle_message(std::vector<uint8_t> &message) override;
};

class DeltaSolCSPlusSensor : public VBusListener {
 public:
  void dump_child_config() override;
  SUB_SENSORS((temperature1, "Temperature 1"),          //
              (temperature2, "Temperature 2"),          //
              (temperature3, "Temperature 3"),          //
              (temperature4, "Temperature 4"),          //
              (temperature5, "Temperature 5"),          //
              (pump_speed1, "Pump Speed 1"),            //
              (pump_speed2, "Pump Speed 2"),            //
              (operating_hours1, "Operating Hours 1"),  //
              (operating_hours2, "Operating Hours 2"),  //
              (heat_quantity, "Heat Quantity"),         //
              (time, "System Time"),                    //
              (version, "FW Version"),                  //
              (flow_rate, "Flow Rate"))

 protected:
  void handle_message(std::vector<uint8_t> &message) override;
};

class DeltaSolBS2Sensor : public VBusListener {
 public:
  void dump_child_config() override;
  SUB_SENSORS((temperature1, "Temperature 1"),          //
              (temperature2, "Temperature 2"),          //
              (temperature3, "Temperature 3"),          //
              (temperature4, "Temperature 4"),          //
              (pump_speed1, "Pump Speed 1"),            //
              (pump_speed2, "Pump Speed 2"),            //
              (operating_hours1, "Operating Hours 1"),  //
              (operating_hours2, "Operating Hours 2"),  //
              (heat_quantity, "Heat Quantity"),         //
              (version, "FW Version"))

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
