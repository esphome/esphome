#include <gtest/gtest.h>

#include <string>
#include <vector>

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

class SubSensorsDumpTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->previous_ = logger::global_logger;
    this->logger_.pre_setup();
    this->logger_.set_log_level(ESPHOME_LOG_LEVEL_DEBUG);
    this->logger_.add_log_callback(this, capture);
  }
  void TearDown() override { logger::global_logger = this->previous_; }

  static void capture(void *instance, uint8_t level, const char *tag, const char *message, size_t len) {
    static_cast<SubSensorsDumpTest *>(instance)->log_ += std::string(message, len) + "\n";
  }

  // Offsets of each needle in the captured log, or npos when it is missing
  std::vector<size_t> find_all_(std::initializer_list<const char *> needles) const {
    std::vector<size_t> found;
    for (const char *needle : needles)
      found.push_back(this->log_.find(needle));
    return found;
  }

  logger::Logger *previous_{nullptr};
  logger::Logger logger_{0};
  std::string log_;
};

TEST_F(SubSensorsDumpTest, LogsEachSetSensorWithItsLabelInOrder) {
  RunHub hub;
  NamedSensor a("Mains Voltage");
  NamedSensor c("Mains Power");
  hub.set_voltage_sensor(&a);
  hub.set_power_sensor(&c);
  hub.dump();
  auto at = this->find_all_({"  Voltage 'Mains Voltage'", "  Power 'Mains Power'"});
  ASSERT_NE(at[0], std::string::npos) << this->log_;
  ASSERT_NE(at[1], std::string::npos) << this->log_;
  EXPECT_LT(at[0], at[1]);
  EXPECT_EQ(this->log_.find("Current"), std::string::npos) << this->log_;
}

TEST_F(SubSensorsDumpTest, OutputMatchesSeparateLogSensorCalls) {
  RunHub hub;
  NamedSensor a("Mains Voltage");
  NamedSensor c("Mains Power");
  c.set_accuracy_decimals(1);
  hub.set_voltage_sensor(&a);
  hub.set_power_sensor(&c);
  hub.dump();
  const std::string from_run = this->log_;
  this->log_.clear();
  Sensor *const unset = nullptr;
  LOG_SENSOR("  ", "Voltage", &a);
  LOG_SENSOR("  ", "Current", unset);
  LOG_SENSOR("  ", "Power", &c);
  ASSERT_FALSE(from_run.empty());
  EXPECT_EQ(from_run, this->log_);
}

TEST_F(SubSensorsDumpTest, EmptyRunLogsNothing) {
  RunHub hub;
  hub.dump();
  EXPECT_EQ(this->log_, "");
}

class SingleHub {
  SUB_SENSORS((temperature, "Temperature"))

 public:
  void dump() const { this->dump_sub_sensors_(TAG); }
};

TEST_F(SubSensorsDumpTest, SingleEntryRun) {
  SingleHub hub;
  NamedSensor t("Room Temperature");
  hub.set_temperature_sensor(&t);
  hub.dump();
  EXPECT_NE(this->log_.find("  Temperature 'Room Temperature'"), std::string::npos) << this->log_;
}

}  // namespace esphome::sensor::testing
