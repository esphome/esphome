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

#define TEST_HUB_SUB_SENSORS(SENSOR) \
  SENSOR(voltage, "Voltage") \
  SENSOR(current, "Current") \
  SENSOR(power, "Power")

class TestHub {
  SUB_SENSORS(TEST_HUB_SUB_SENSORS)

 public:
  Sensor *const *sub_sensors() const { return this->sub_sensors_; }
  void dump() const { this->dump_sub_sensors_(TAG); }
};

TEST(SubSensorsTest, SettersFillTheListInDeclarationOrder) {
  TestHub hub;
  Sensor a, c;
  hub.set_voltage_sensor(&a);
  hub.set_power_sensor(&c);
  EXPECT_EQ(hub.sub_sensors()[0], &a);
  EXPECT_EQ(hub.sub_sensors()[1], nullptr);
  EXPECT_EQ(hub.sub_sensors()[2], &c);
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
  TestHub hub;
  NamedSensor a("Mains Voltage");
  NamedSensor c("Mains Power");
  c.set_accuracy_decimals(1);
  hub.set_voltage_sensor(&a);
  hub.set_power_sensor(&c);
  const std::string from_list = capture_log([&] { hub.dump(); });
  Sensor *const unset = nullptr;
  const std::string expected = capture_log([&] {
    LOG_SENSOR("  ", "Voltage", &a);
    LOG_SENSOR("  ", "Current", unset);
    LOG_SENSOR("  ", "Power", &c);
  });
  ASSERT_NE(from_list.find("Mains Power"), std::string::npos) << from_list;
  EXPECT_EQ(from_list, expected);
}

TEST(SubSensorsTest, UnsetSensorsLogNothing) {
  TestHub hub;
  EXPECT_EQ(capture_log([&] { hub.dump(); }), "");
}

#define SINGLE_HUB_SUB_SENSORS(SENSOR) SENSOR(temperature, "Temperature")

class SingleHub {
  SUB_SENSORS(SINGLE_HUB_SUB_SENSORS)

 public:
  void dump() const { this->dump_sub_sensors_(TAG); }
};

TEST(SubSensorsTest, SingleEntryList) {
  SingleHub hub;
  NamedSensor t("Room Temperature");
  hub.set_temperature_sensor(&t);
  const std::string from_list = capture_log([&] { hub.dump(); });
  ASSERT_NE(from_list.find("Room Temperature"), std::string::npos) << from_list;
  EXPECT_EQ(from_list, capture_log([&] { LOG_SENSOR("  ", "Temperature", &t); }));
}

// An optional part of the list that this build leaves out, as the SUB_SENSORS comment describes.
#define OPTIONAL_HUB_EXTRA_SUB_SENSORS(SENSOR)
#define OPTIONAL_HUB_SUB_SENSORS(SENSOR) \
  SENSOR(temperature, "Temperature") \
  OPTIONAL_HUB_EXTRA_SUB_SENSORS(SENSOR) \
  SENSOR(humidity, "Humidity")

class OptionalHub {
  SUB_SENSORS(OPTIONAL_HUB_SUB_SENSORS)

 public:
  static constexpr size_t size() { return sizeof(sub_sensors_) / sizeof(sub_sensors_[0]); }
  void dump() const { this->dump_sub_sensors_(TAG); }
};

TEST(SubSensorsTest, EmptyOptionalPartAddsNothing) {
  static_assert(OptionalHub::size() == 2);
  OptionalHub hub;
  NamedSensor h("Room Humidity");
  hub.set_humidity_sensor(&h);
  EXPECT_EQ(capture_log([&] { hub.dump(); }), capture_log([&] { LOG_SENSOR("  ", "Humidity", &h); }));
}

}  // namespace esphome::sensor::testing
