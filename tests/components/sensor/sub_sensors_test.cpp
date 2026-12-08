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

// Wrappers for entries that only some builds have, as the SUB_SENSORS comment describes.
#define TEST_KEEP(entry) entry
#define TEST_DROP(entry)

class TestHub {
  SUB_SENSORS((voltage, "Voltage")             //
              TEST_DROP((dropped, "Dropped"))  //
              (current, "Current")             //
              TEST_KEEP((power, "Power")))

 public:
  void dump() const { this->dump_sub_sensors_(TAG); }
};
static_assert(sizeof(TestHub) == 3 * sizeof(Sensor *));  // the dropped entry takes no slot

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
  const std::string expected = capture_log([&] {
    LOG_SENSOR("  ", "Voltage", &a);
    LOG_SENSOR("  ", "Current", nullptr);
    LOG_SENSOR("  ", "Power", &c);
  });
  ASSERT_NE(from_list.find("Mains Power"), std::string::npos) << from_list;
  EXPECT_EQ(from_list, expected);
}

class SingleHub {
  SUB_SENSORS((temperature, "Temperature"))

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

}  // namespace esphome::sensor::testing
