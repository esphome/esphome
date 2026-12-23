// Sensors that are missing at boot and appear later, on a simulated bus with devices that can be plugged and unplugged.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "esphome/components/dallas_temp/dallas_temp.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::dallas_temp::testing {

static constexpr uint32_t SEARCH_INTERVAL_MS = 30000;  // Mirrors the bus
static constexpr uint32_t WAIT_9_BIT_MS = 94;
static constexpr uint32_t EEPROM_WAIT_MS = 20;

struct FakeDS18B20 {
  FakeDS18B20(uint8_t serial, float celsius) {
    const uint8_t rom[7] = {0x28, serial};
    this->address = rom[0] | (uint64_t{serial} << 8) | (uint64_t{crc8(rom, 7)} << 56);
    this->raw = static_cast<int16_t>(celsius * 16);
  }
  uint64_t address;
  int16_t raw;
  uint8_t alarms[2]{0x4B, 0x46};
  bool corrupt_alarm{false};  ///< The next scratch pad write stores a wrong high alarm
  uint8_t config{0x7F};       // 12 bits, as delivered
  unsigned conversions{0};
  unsigned eeprom_writes{0};
  unsigned lost_writes{0};          ///< This many scratch pad writes have no effect
  bool corrupt_after_write{false};  ///< The first read after a scratch pad write has a bad checksum
  uint32_t eeprom_start_ms{0};
  unsigned disturbed_eeprom{0};  ///< Conversions that started before the EEPROM write was done
  bool present{true};
};

class FakeBus final : public one_wire::OneWireBus {
 public:
  std::vector<FakeDS18B20 *> devices;
  unsigned searches{0};
  bool fail_eeprom_copy{false};  ///< The next bus reset after a resolution check fails

  void write8(uint8_t val) override {
    switch (this->state_) {
      case State::ROM_COMMAND:
        this->state_ = val == 0x55 ? State::ADDRESS : State::IDLE;
        break;
      case State::COMMAND:
        this->command_(val);
        break;
      case State::WRITE_SCRATCH_PAD:
        if (this->position_ < 2 && this->selected_->lost_writes == 0) {
          this->selected_->alarms[this->position_] = this->selected_->corrupt_alarm ? val ^ 0x01 : val;
          this->selected_->corrupt_alarm = false;
        }
        if (++this->position_ == 3) {
          if (this->selected_->lost_writes == 0) {
            this->selected_->config = val;
          } else {
            this->selected_->lost_writes--;
          }
          this->state_ = State::IDLE;
        }
        break;
      default:
        break;
    }
  }
  void write64(uint64_t val) override {
    ASSERT_EQ(this->state_, State::ADDRESS);
    this->selected_ = nullptr;
    for (auto *device : this->devices) {
      if (device->present && device->address == val)
        this->selected_ = device;
    }
    this->state_ = this->selected_ != nullptr ? State::COMMAND : State::IDLE;
  }
  uint8_t read8() override {
    if (this->state_ != State::READ_SCRATCH_PAD)
      return 0xFF;
    const auto raw = static_cast<uint16_t>(this->selected_->raw);
    uint8_t pad[9] = {static_cast<uint8_t>(raw),
                      static_cast<uint8_t>(raw >> 8),
                      this->selected_->alarms[0],
                      this->selected_->alarms[1],
                      this->selected_->config,
                      0xFF,
                      0,
                      0x10};
    pad[8] = crc8(pad, 8) ^ this->crc_error_;
    return pad[this->position_++ % 9];
  }
  uint64_t read64() override { return 0; }

 protected:
  enum class State : uint8_t { IDLE, ROM_COMMAND, ADDRESS, COMMAND, READ_SCRATCH_PAD, WRITE_SCRATCH_PAD };

  int reset_int() override {
    if (this->fail_eeprom_copy && this->checking_) {
      this->fail_eeprom_copy = false;
      this->state_ = State::IDLE;
      return 0;
    }
    this->checking_ = false;
    this->state_ = State::ROM_COMMAND;
    return std::any_of(this->devices.begin(), this->devices.end(), [](auto *d) { return d->present; }) ? 1 : 0;
  }
  void reset_search() override {
    this->searches++;
    this->search_position_ = 0;
  }
  // Real devices answer in the order of their address bits, lowest bit first
  uint64_t search_int() override {
    std::vector<uint64_t> found;
    for (auto *device : this->devices) {
      if (device->present)
        found.push_back(device->address);
    }
    std::sort(found.begin(), found.end(), [](uint64_t a, uint64_t b) {
      const uint64_t lowest_difference = (a ^ b) & -(a ^ b);
      return (a & lowest_difference) == 0 && a != b;
    });
    return this->search_position_ < found.size() ? found[this->search_position_++] : 0;
  }
  void command_(uint8_t command) {
    this->state_ = State::IDLE;
    this->position_ = 0;
    if (command == 0x44) {
      this->selected_->conversions++;
      if (this->selected_->eeprom_writes != 0 && millis() - this->selected_->eeprom_start_ms < 10)
        this->selected_->disturbed_eeprom++;
    }
    if (command == 0x48) {
      this->selected_->eeprom_writes++;
      this->selected_->eeprom_start_ms = millis();
    }
    if (command == 0xBE) {
      this->state_ = State::READ_SCRATCH_PAD;
      this->crc_error_ = this->selected_->corrupt_after_write && this->wrote_ ? 0xFF : 0;
      if (this->crc_error_ != 0)
        this->selected_->corrupt_after_write = false;
    }
    this->checking_ = command == 0xBE && this->wrote_;
    this->wrote_ = command == 0x4E;
    if (command == 0x4E)
      this->state_ = State::WRITE_SCRATCH_PAD;
  }

  State state_{State::IDLE};
  FakeDS18B20 *selected_{nullptr};
  size_t position_{0};
  uint8_t crc_error_{0};
  bool wrote_{false};
  bool checking_{false};  ///< Reads back a scratch pad that was just written
  size_t search_position_{0};
};

class TestSensor {
 public:
  explicit TestSensor(FakeBus &bus) {
    this->sensor.set_one_wire_bus(&bus);
    this->sensor.set_resolution(9);
    this->sensor.add_on_state_callback([this](float) { this->publications++; });
  }
  ~TestSensor() {
    App.scheduler.cancel_timeout(&this->sensor, uint32_t{0});
    App.scheduler.call(millis());
  }
  DallasTemperatureSensor sensor;
  unsigned publications{0};
};

class LateSensor : public ::testing::Test {
 protected:
  // Bit 0 of the serial decides first: a sorts before b, b before c
  FakeDS18B20 a_{0x00, 10.0f};
  FakeDS18B20 b_{0x02, 20.0f};
  FakeDS18B20 c_{0x01, 30.0f};
  FakeBus bus_;
  uint32_t now_{100000};

  void SetUp() override {
    this->bus_.devices = {&this->a_, &this->b_, &this->c_};
    for (auto *device : this->bus_.devices)
      device->present = false;
  }

  void boot_(std::initializer_list<TestSensor *> sensors) {
    this->bus_.search();
    for (auto *sensor : sensors)
      sensor->sensor.setup();
    this->bus_.searches = 0;
  }

  /// One polling cycle of all sensors, \p after_ms later on the loop clock
  void cycle_(std::initializer_list<TestSensor *> sensors, uint32_t after_ms = SEARCH_INTERVAL_MS) {
    this->now_ += after_ms;
    {
      LoopBlockingGuard guard{nullptr, nullptr, this->now_};
      for (auto *sensor : sensors)
        sensor->sensor.update();
    }
    for (const uint32_t wait : {EEPROM_WAIT_MS, WAIT_9_BIT_MS}) {
      App.scheduler.call(millis());
      delay(wait + 10);
      App.scheduler.call(millis());
    }
  }
};

TEST_F(LateSensor, MissingSensorPublishesNanOnEveryUpdate) {
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  this->cycle_({&sensor});
  EXPECT_EQ(sensor.publications, 1u);
  EXPECT_TRUE(std::isnan(sensor.sensor.state));
  EXPECT_TRUE(sensor.sensor.status_has_warning());
  this->cycle_({&sensor}, 1000);
  EXPECT_EQ(sensor.publications, 2u);
}

TEST_F(LateSensor, FoundLaterWithTheConfiguredResolution) {
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  this->cycle_({&sensor});
  this->a_.present = true;
  this->cycle_({&sensor});
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
  EXPECT_FALSE(sensor.sensor.status_has_warning());
  EXPECT_EQ(this->a_.config, 0x1F);
  EXPECT_EQ(this->a_.eeprom_writes, 1u);
  EXPECT_EQ(this->a_.disturbed_eeprom, 0u);
  // The EEPROM wears out, so it is written only once
  this->cycle_({&sensor});
  EXPECT_EQ(this->a_.eeprom_writes, 1u);
  EXPECT_EQ(this->a_.conversions, 2u);
}

TEST_F(LateSensor, LostResolutionWriteIsRepeated) {
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  this->a_.present = true;
  this->a_.lost_writes = 1;
  this->cycle_({&sensor});
  EXPECT_EQ(this->a_.config, 0x1F);
  EXPECT_EQ(this->a_.eeprom_writes, 1u);
}

TEST_F(LateSensor, ResolutionReachesTheEepromAfterAFailedCheck) {
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  this->a_.present = true;
  this->a_.corrupt_after_write = true;
  this->cycle_({&sensor});
  EXPECT_TRUE(std::isnan(sensor.sensor.state));
  EXPECT_EQ(this->a_.eeprom_writes, 0u);
  this->cycle_({&sensor});
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
  EXPECT_EQ(this->a_.eeprom_writes, 1u);
}

TEST_F(LateSensor, ResolutionReachesTheEepromAfterAFailedCheckInSetup) {
  this->a_.present = true;
  this->a_.corrupt_after_write = true;
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  EXPECT_EQ(this->a_.eeprom_writes, 0u);
  this->cycle_({&sensor});
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
  EXPECT_EQ(this->a_.eeprom_writes, 1u);
}

TEST_F(LateSensor, FailedEepromCopyIsRepeated) {
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  this->a_.present = true;
  this->bus_.fail_eeprom_copy = true;
  this->cycle_({&sensor});
  EXPECT_TRUE(std::isnan(sensor.sensor.state));
  EXPECT_EQ(this->a_.eeprom_writes, 0u);
  this->cycle_({&sensor});
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
  EXPECT_EQ(this->a_.eeprom_writes, 1u);
}

TEST_F(LateSensor, WrongAlarmValuesDoNotReachTheEeprom) {
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  this->a_.present = true;
  this->a_.corrupt_alarm = true;
  this->cycle_({&sensor});
  EXPECT_FALSE(this->a_.corrupt_alarm);
  EXPECT_EQ(this->a_.alarms[0], 0x4B);
  EXPECT_EQ(this->a_.alarms[1], 0x46);
  EXPECT_EQ(this->a_.eeprom_writes, 1u);
}

// Such a sensor still measured before, so it must not stay at NaN
TEST_F(LateSensor, SensorThatIgnoresTheResolutionStillMeasures) {
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  this->a_.present = true;
  this->a_.lost_writes = 1000;
  this->cycle_({&sensor});
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
  EXPECT_EQ(this->a_.eeprom_writes, 0u);
}

TEST_F(LateSensor, AllSensorsOfABusShareOneSearchPerInterval) {
  TestSensor first(this->bus_), second(this->bus_);
  first.sensor.set_index(0);
  second.sensor.set_index(1);
  this->boot_({&first, &second});
  this->cycle_({&first, &second});
  EXPECT_EQ(this->bus_.searches, 1u);
  this->cycle_({&first, &second}, SEARCH_INTERVAL_MS - 1);
  EXPECT_EQ(this->bus_.searches, 1u);
  this->cycle_({&first, &second}, 1);
  EXPECT_EQ(this->bus_.searches, 2u);
}

TEST_F(LateSensor, AmbiguousBusStaysNanWithoutSearching) {
  this->a_.present = this->b_.present = true;
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  this->cycle_({&sensor});
  EXPECT_EQ(sensor.publications, 1u);
  EXPECT_TRUE(std::isnan(sensor.sensor.state));
  EXPECT_EQ(this->bus_.searches, 0u);
}

TEST_F(LateSensor, TwoSensorsAfterAnEmptyBootStayAmbiguous) {
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  this->a_.present = this->b_.present = true;
  this->cycle_({&sensor});
  EXPECT_TRUE(std::isnan(sensor.sensor.state));
  const unsigned searches = this->bus_.searches;
  this->cycle_({&sensor});
  EXPECT_EQ(sensor.publications, 2u);
  EXPECT_TRUE(std::isnan(sensor.sensor.state));
  EXPECT_EQ(this->bus_.searches, searches);
}

TEST_F(LateSensor, IndexOfTheLastSensor) {
  this->a_.present = this->b_.present = true;
  TestSensor first(this->bus_), second(this->bus_), third(this->bus_);
  first.sensor.set_index(0);
  second.sensor.set_index(1);
  third.sensor.set_index(2);
  this->boot_({&first, &second, &third});
  this->c_.present = true;
  this->cycle_({&first, &second, &third});
  EXPECT_FLOAT_EQ(first.sensor.state, 10.0f);
  EXPECT_FLOAT_EQ(second.sensor.state, 20.0f);
  EXPECT_FLOAT_EQ(third.sensor.state, 30.0f);
}

TEST_F(LateSensor, IndexNeverMovesToAnotherSensor) {
  this->b_.present = this->c_.present = true;
  TestSensor first(this->bus_), second(this->bus_), third(this->bus_);
  first.sensor.set_index(0);
  second.sensor.set_index(1);
  third.sensor.set_index(2);
  this->boot_({&first, &second, &third});
  this->a_.present = true;  // Sorts before the others, so index 2 would now be c, which index 1 already has
  this->cycle_({&first, &second, &third});
  EXPECT_FLOAT_EQ(first.sensor.state, 20.0f);
  EXPECT_FLOAT_EQ(second.sensor.state, 30.0f);
  EXPECT_EQ(third.publications, 1u);
  EXPECT_TRUE(std::isnan(third.sensor.state));
}

TEST_F(LateSensor, AllIndexesFoundAfterAnEmptyBoot) {
  TestSensor first(this->bus_), second(this->bus_);
  first.sensor.set_index(0);
  second.sensor.set_index(1);
  this->boot_({&first, &second});
  this->a_.present = this->b_.present = true;
  this->cycle_({&first, &second});
  EXPECT_FLOAT_EQ(first.sensor.state, 10.0f);
  EXPECT_FLOAT_EQ(second.sensor.state, 20.0f);
}

TEST_F(LateSensor, FixedAddressGetsItsResolutionLater) {
  TestSensor sensor(this->bus_);
  sensor.sensor.set_address(this->a_.address);
  this->boot_({&sensor});
  this->cycle_({&sensor});
  EXPECT_TRUE(std::isnan(sensor.sensor.state));
  this->a_.present = true;
  this->cycle_({&sensor});
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
  EXPECT_EQ(this->a_.config, 0x1F);
  EXPECT_EQ(this->bus_.searches, 0u);
}

TEST_F(LateSensor, DropoutWhileRunning) {
  this->a_.present = true;
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  this->cycle_({&sensor});
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
  this->a_.present = false;
  this->cycle_({&sensor});
  EXPECT_TRUE(std::isnan(sensor.sensor.state));
  this->a_.present = true;
  this->cycle_({&sensor});
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
  EXPECT_EQ(this->bus_.searches, 0u);
}

TEST_F(LateSensor, ReplacedSensorIsNotTakenOver) {
  this->a_.present = true;
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  this->a_.present = false;
  this->b_.present = true;
  this->cycle_({&sensor});
  EXPECT_TRUE(std::isnan(sensor.sensor.state));
  EXPECT_EQ(this->b_.conversions, 0u);
}

}  // namespace esphome::dallas_temp::testing
