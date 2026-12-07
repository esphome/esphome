#include <gtest/gtest.h>

#include "esphome/components/sensor/sensor.h"

namespace esphome::sensor::testing {

static constexpr const char *const TAG = "sub_sensors_test";

class NamedSensor : public Sensor {
 public:
  explicit NamedSensor(const char *name) { this->configure_entity_(name, 0, 0); }
};

class RunHub {
  SUB_SENSORS((voltage, "Voltage"),  //
              (current, "Current"),  //
              (power, "Power"))

 public:
  // The dump walks the run from its first member, so the members must sit next to each other in order
  Sensor *const *run() const { return &this->voltage_sensor_; }
  void dump() const { this->dump_sub_sensors_(TAG); }
};

TEST(SubSensorsTest, SettersFillOneRunInDeclarationOrder) {
  RunHub hub;
  Sensor a, c;
  hub.set_voltage_sensor(&a);
  hub.set_power_sensor(&c);
  EXPECT_EQ(hub.run()[0], &a);
  EXPECT_EQ(hub.run()[1], nullptr);
  EXPECT_EQ(hub.run()[2], &c);
}

// Host tests cannot capture the log; this walks the whole run and its labels, which ASan checks stay in bounds
TEST(SubSensorsTest, DumpWalksTheRunWithUnsetEntries) {
  RunHub hub;
  NamedSensor a("Mains Voltage");
  NamedSensor c("Mains Power");
  hub.set_voltage_sensor(&a);
  hub.set_power_sensor(&c);
  hub.dump();
  RunHub empty;
  empty.dump();
}

class SingleHub {
  SUB_SENSORS((temperature, "Temperature"))

 public:
  void dump() const { this->dump_sub_sensors_(TAG); }
};

TEST(SubSensorsTest, SingleEntryRun) {
  SingleHub hub;
  NamedSensor t("Room Temperature");
  hub.set_temperature_sensor(&t);
  hub.dump();
}

}  // namespace esphome::sensor::testing
