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

class RunHub {
  SUB_SENSORS((voltage, "Voltage"),  //
              (current, "Current"),  //
              (power, "Power"))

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

class SingleHub {
  SUB_SENSORS((temperature, "Temperature"))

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

// The largest run the macro supports, so every step of its expansion chain is used.
class MaxHub {
  SUB_SENSORS((s01, "S01"),  //
              (s02, "S02"),  //
              (s03, "S03"),  //
              (s04, "S04"),  //
              (s05, "S05"),  //
              (s06, "S06"),  //
              (s07, "S07"),  //
              (s08, "S08"),  //
              (s09, "S09"),  //
              (s10, "S10"),  //
              (s11, "S11"),  //
              (s12, "S12"),  //
              (s13, "S13"),  //
              (s14, "S14"),  //
              (s15, "S15"),  //
              (s16, "S16"),  //
              (s17, "S17"),  //
              (s18, "S18"),  //
              (s19, "S19"),  //
              (s20, "S20"),  //
              (s21, "S21"),  //
              (s22, "S22"),  //
              (s23, "S23"),  //
              (s24, "S24"),  //
              (s25, "S25"),  //
              (s26, "S26"),  //
              (s27, "S27"),  //
              (s28, "S28"),  //
              (s29, "S29"),  //
              (s30, "S30"),  //
              (s31, "S31"),  //
              (s32, "S32"),  //
              (s33, "S33"),  //
              (s34, "S34"),  //
              (s35, "S35"),  //
              (s36, "S36"),  //
              (s37, "S37"),  //
              (s38, "S38"),  //
              (s39, "S39"),  //
              (s40, "S40"),  //
              (s41, "S41"),  //
              (s42, "S42"),  //
              (s43, "S43"),  //
              (s44, "S44"),  //
              (s45, "S45"),  //
              (s46, "S46"),  //
              (s47, "S47"),  //
              (s48, "S48"))

 public:
  Sensor *const *run() const { return this->sub_sensors_; }
  void dump() const { this->dump_sub_sensors_(TAG); }
  static constexpr size_t size() { return sizeof(sub_sensors_) / sizeof(sub_sensors_[0]); }
};

TEST(SubSensorsTest, MaxSizeRun) {
  static_assert(MaxHub::size() == 48);
  MaxHub hub;
  NamedSensor first("First");
  NamedSensor last("Last");
  hub.set_s01_sensor(&first);
  hub.set_s48_sensor(&last);
  EXPECT_EQ(hub.run()[0], &first);
  EXPECT_EQ(hub.run()[47], &last);
  const std::string from_run = capture_log([&] { hub.dump(); });
  ASSERT_NE(from_run.find("Last"), std::string::npos) << from_run;
  EXPECT_EQ(from_run, capture_log([&] {
              LOG_SENSOR("  ", "S01", &first);
              LOG_SENSOR("  ", "S48", &last);
            }));
}

}  // namespace esphome::sensor::testing
