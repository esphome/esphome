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
#define TEST_KEEP(...) __VA_ARGS__
#define TEST_DROP(...)

class TestHub {
  SUB_SENSORS((voltage, "Voltage"), TEST_DROP((dropped, "Dropped"), (gone, "Gone")), (current, "Current"),
              TEST_KEEP((power, "Power")))

 public:
  void dump() const { LOG_SUB_SENSORS(this); }
};
static_assert(sizeof(TestHub) == 3 * sizeof(Sensor *));  // dropped entries take no slot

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
  void dump() const { LOG_SUB_SENSORS(this); }
};

TEST(SubSensorsTest, SingleEntryList) {
  SingleHub hub;
  NamedSensor t("Room Temperature");
  hub.set_temperature_sensor(&t);
  const std::string from_list = capture_log([&] { hub.dump(); });
  ASSERT_NE(from_list.find("Room Temperature"), std::string::npos) << from_list;
  EXPECT_EQ(from_list, capture_log([&] { LOG_SENSOR("  ", "Temperature", &t); }));
}

// 128 entries, the documented maximum: p0 .. p7 for each of the 16 prefixes.
#define TEST_E8(p) \
  (p##0, #p "0"), (p##1, #p "1"), (p##2, #p "2"), (p##3, #p "3"), (p##4, #p "4"), (p##5, #p "5"), (p##6, #p "6"), \
      (p##7, #p "7")
#define TEST_E64(p) \
  TEST_E8(p##a), TEST_E8(p##b), TEST_E8(p##c), TEST_E8(p##d), TEST_E8(p##e), TEST_E8(p##f), TEST_E8(p##g), TEST_E8(p##h)

class MaxHub {
  SUB_SENSORS(TEST_E64(x), TEST_E64(y))

 public:
  void dump() const { LOG_SUB_SENSORS(this); }
};
static_assert(sizeof(MaxHub) == 128 * sizeof(Sensor *));

TEST(SubSensorsTest, MaxEntryList) {
  MaxHub hub;
  NamedSensor first("First Sensor");
  NamedSensor last("Last Sensor");
  hub.set_xa0_sensor(&first);
  hub.set_yh7_sensor(&last);
  const std::string from_list = capture_log([&] { hub.dump(); });
  ASSERT_NE(from_list.find("Last Sensor"), std::string::npos) << from_list;
  EXPECT_EQ(from_list.find(capture_log([&] { LOG_SENSOR("  ", "xa0", &first); })), 0u);
  EXPECT_NE(from_list.find(capture_log([&] { LOG_SENSOR("  ", "yh7", &last); })), std::string::npos);
}

}  // namespace esphome::sensor::testing
