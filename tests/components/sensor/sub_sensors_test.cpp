#include <gtest/gtest.h>

#include <regex>
#include <string>

#include "esphome/components/logger/logger.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::sensor::testing {

static constexpr const char *const TAG = "sub_sensors_test";

class NamedSensor : public Sensor {
 public:
  explicit NamedSensor(const char *name) { this->configure_entity_(name, 0, 0); }
};

#define RUN_HUB_SUB_SENSORS(X) \
  X(voltage, "Voltage") \
  X(current, "Current") \
  X(power, "Power")

class RunHub {
  SUB_SENSORS(RUN_HUB_SUB_SENSORS)

 public:
  Sensor *const *run() const { return this->sub_sensors_; }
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

// Returns what dump() logged, without the host logger's [HH:MM:SS] prefixes so two captures compare equal.
// The test logger only prints while it has a baud rate.
template<typename F> std::string capture_log(F &&dump) {
  const uint32_t baud_rate = logger::global_logger->get_baud_rate();
  logger::global_logger->set_baud_rate(115200);
  ::testing::internal::CaptureStdout();
  dump();
  std::string log = ::testing::internal::GetCapturedStdout();
  logger::global_logger->set_baud_rate(baud_rate);
  return std::regex_replace(log, std::regex(R"(\[\d\d:\d\d:\d\d\])"), "");
}

TEST(SubSensorsTest, DumpMatchesSeparateLogSensorCalls) {
  RunHub hub;
  NamedSensor a("Mains Voltage");
  NamedSensor c("Mains Power");
  c.set_accuracy_decimals(1);
  hub.set_voltage_sensor(&a);
  hub.set_power_sensor(&c);
  const std::string from_run = capture_log([&] { hub.dump(); });
  Sensor *const unset = nullptr;
  const std::string expected = capture_log([&] {
    LOG_SENSOR("  ", "Voltage", &a);
    LOG_SENSOR("  ", "Current", unset);
    LOG_SENSOR("  ", "Power", &c);
  });
  ASSERT_NE(from_run.find("Mains Power"), std::string::npos) << from_run;
  EXPECT_EQ(from_run, expected);
}

TEST(SubSensorsTest, EmptyRunLogsNothing) {
  RunHub hub;
  EXPECT_EQ(capture_log([&] { hub.dump(); }), "");
}

#define SINGLE_HUB_SUB_SENSORS(X) X(temperature, "Temperature")

class SingleHub {
  SUB_SENSORS(SINGLE_HUB_SUB_SENSORS)

 public:
  void dump() const { this->dump_sub_sensors_(TAG); }
};

TEST(SubSensorsTest, SingleEntryRun) {
  SingleHub hub;
  NamedSensor t("Room Temperature");
  hub.set_temperature_sensor(&t);
  const std::string from_run = capture_log([&] { hub.dump(); });
  ASSERT_NE(from_run.find("Room Temperature"), std::string::npos) << from_run;
  EXPECT_EQ(from_run, capture_log([&] { LOG_SENSOR("  ", "Temperature", &t); }));
}

}  // namespace esphome::sensor::testing
