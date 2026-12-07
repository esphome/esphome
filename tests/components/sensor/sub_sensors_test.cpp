#include <gtest/gtest.h>

#include "esphome/components/sensor/sensor.h"

namespace esphome::sensor::testing {

static constexpr const char *const TAG = "sub_sensors_test";

class NamedSensor : public Sensor {
 public:
  explicit NamedSensor(const char *name) { this->configure_entity_(name, 0, 0); }
};

class RunHub {
  SUB_SENSORS((voltage, "Voltage"), (current, "Current"), (power, "Power"))

 public:
  Sensor *voltage() const { return this->voltage_sensor_; }
  Sensor *current() const { return this->current_sensor_; }
  Sensor *power() const { return this->power_sensor_; }
  // The dump walks the run from its first member, so the members must sit next to each other in order
  Sensor *const *run() const { return &this->voltage_sensor_; }
  bool members_in_order() const {
    return &this->current_sensor_ == &this->voltage_sensor_ + 1 && &this->power_sensor_ == &this->voltage_sensor_ + 2;
  }
  void dump() const { this->dump_sub_sensors_(TAG); }
};

TEST(SubSensorsTest, SettersStoreIntoTheNamedMembers) {
  RunHub hub;
  Sensor a, b;
  hub.set_voltage_sensor(&a);
  hub.set_power_sensor(&b);
  EXPECT_EQ(hub.voltage(), &a);
  EXPECT_EQ(hub.current(), nullptr);
  EXPECT_EQ(hub.power(), &b);
}

TEST(SubSensorsTest, MembersFormOneRunInDeclarationOrder) {
  RunHub hub;
  Sensor a, b, c;
  hub.set_voltage_sensor(&a);
  hub.set_current_sensor(&b);
  hub.set_power_sensor(&c);
  EXPECT_TRUE(hub.members_in_order());
  EXPECT_EQ(hub.run()[0], &a);
  EXPECT_EQ(hub.run()[1], &b);
  EXPECT_EQ(hub.run()[2], &c);
}

// Host tests cannot capture the log; this walks the whole run, which ASan checks stays inside the members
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
  Sensor *temperature() const { return this->temperature_sensor_; }
  void dump() const { this->dump_sub_sensors_(TAG); }
};

TEST(SubSensorsTest, SingleEntryRun) {
  SingleHub hub;
  NamedSensor t("Room Temperature");
  hub.set_temperature_sensor(&t);
  EXPECT_EQ(hub.temperature(), &t);
  hub.dump();
}

}  // namespace esphome::sensor::testing
