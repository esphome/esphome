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

static constexpr uint32_t WAIT_9_BIT_MS = 94;
static constexpr uint32_t WAIT_10_BIT_MS = 188;
static constexpr uint32_t WAIT_12_BIT_MS = 750;
static constexpr uint32_t EEPROM_WAIT_MS = 20;

struct FakeDS18B20 {
  FakeDS18B20(uint8_t serial, float celsius, uint8_t family = 0x28) {
    const uint8_t rom[7] = {family, serial};
    this->address = rom[0] | (uint64_t{serial} << 8) | (uint64_t{crc8(rom, 7)} << 56);
    this->raw = static_cast<int16_t>(celsius * 16);
  }
  uint64_t address;
  int16_t raw;
  uint8_t config{0x7F};  // 12 bits, as delivered
  uint8_t eeprom_config{0x7F};
  unsigned conversions{0};
  unsigned eeprom_writes{0};
  uint8_t writable{0xFF};  ///< Bits of the configuration that a write changes
  uint32_t eeprom_start_ms{0};
  unsigned disturbed_eeprom{0};  ///< Conversions that started before the EEPROM write was done
  bool present{true};
  unsigned lost_writes{0};    ///< Writes to the scratch pad that do not arrive
  int resets_until_lost{-1};  ///< Presence pulses after a write until the contact is lost, -1 for never
  bool written{false};
  bool reads_zeros{false};  ///< As if the data line was shorted after the reset
};

class FakeBus final : public one_wire::OneWireBus {
 public:
  using one_wire::OneWireBus::SEARCH_AGAIN_INTERVAL_MS;

  std::vector<FakeDS18B20 *> devices;
  unsigned searches{0};

  void write8(uint8_t val) override {
    switch (this->state_) {
      case State::ROM_COMMAND:
        this->state_ = val == 0x55 ? State::ADDRESS : State::IDLE;
        break;
      case State::COMMAND:
        this->command_(val);
        break;
      case State::WRITE_SCRATCH_PAD:
        if (++this->position_ == 3) {
          const uint8_t writable = this->selected_->lost_writes == 0 ? this->selected_->writable : 0;
          this->selected_->config = (this->selected_->config & ~writable) | (val & writable);
          if (this->selected_->lost_writes != 0)
            this->selected_->lost_writes--;
          this->selected_->written = true;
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
    if (this->selected_->reads_zeros)
      return 0;
    const auto raw = static_cast<uint16_t>(this->selected_->raw);
    uint8_t pad[9] = {
        static_cast<uint8_t>(raw), static_cast<uint8_t>(raw >> 8), 0x4B, 0x46, this->selected_->config, 0xFF, 0, 0x10};
    pad[8] = crc8(pad, 8);
    return pad[this->position_++ % 9];
  }
  uint64_t read64() override { return 0; }

 protected:
  enum class State : uint8_t { IDLE, ROM_COMMAND, ADDRESS, COMMAND, READ_SCRATCH_PAD, WRITE_SCRATCH_PAD };

  int reset_int() override {
    this->state_ = State::ROM_COMMAND;
    for (auto *device : this->devices) {
      if (!device->written || device->resets_until_lost < 0)
        continue;
      if (device->resets_until_lost == 0)
        device->present = false;
      device->resets_until_lost--;
    }
    return std::any_of(this->devices.begin(), this->devices.end(), [](auto *d) { return d->present; }) ? 1 : 0;
  }
  void reset_search() override {
    this->searches++;
    this->search_position_ = 0;
  }
  // The list is in search order
  uint64_t search_int() override {
    while (this->search_position_ < this->devices.size()) {
      const auto *device = this->devices[this->search_position_++];
      if (device->present)
        return device->address;
    }
    return 0;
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
      this->selected_->eeprom_config = this->selected_->config;
      this->selected_->eeprom_start_ms = millis();
    }
    if (command == 0xBE)
      this->state_ = State::READ_SCRATCH_PAD;
    if (command == 0x4E)
      this->state_ = State::WRITE_SCRATCH_PAD;
  }

  State state_{State::IDLE};
  FakeDS18B20 *selected_{nullptr};
  size_t position_{0};
  size_t search_position_{0};
};

class TestSensor {
 public:
  explicit TestSensor(FakeBus &bus, uint8_t resolution = 9) {
    this->sensor.set_one_wire_bus(&bus);
    this->sensor.set_resolution(resolution);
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
  void cycle_(std::initializer_list<TestSensor *> sensors, uint32_t after_ms = FakeBus::SEARCH_AGAIN_INTERVAL_MS) {
    this->now_ += after_ms;
    {
      LoopBlockingGuard guard{nullptr, nullptr, this->now_};
      for (auto *sensor : sensors)
        sensor->sensor.update();
    }
    for (int loop = 0; this->bus_.is_searching() && loop < 100; loop++)
      App.scheduler.call(millis());
    EXPECT_FALSE(this->bus_.is_searching());
    for (const uint32_t wait : {EEPROM_WAIT_MS, WAIT_9_BIT_MS}) {
      App.scheduler.call(millis());
      this->wait_(wait + 10);
    }
  }

  /// Move the clock on and run what is due
  void wait_(uint32_t ms) {
    delay(ms);
    App.scheduler.call(millis());
  }

  /// The first update starts the search, the next one uses its result
  void find_(std::initializer_list<TestSensor *> sensors) {
    this->cycle_(sensors);
    this->cycle_(sensors, 1000);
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

// As with on_value and component.update. Without the limit here it would never return.
TEST_F(LateSensor, UpdateFromAnAutomationDoesNotRecurse) {
  TestSensor sensor(this->bus_), fixed(this->bus_);
  fixed.sensor.set_address(this->a_.address);
  for (auto *s : {&sensor, &fixed}) {
    s->sensor.add_on_state_callback([s](float) {
      if (s->publications < 5)
        s->sensor.update();
    });
  }
  this->boot_({&sensor, &fixed});
  sensor.sensor.update();
  EXPECT_EQ(sensor.publications, 1u);
  fixed.sensor.update();
  EXPECT_EQ(fixed.publications, 1u);
  sensor.sensor.update();
  EXPECT_EQ(sensor.publications, 2u);
}

TEST_F(LateSensor, FoundLaterWithTheConfiguredResolution) {
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  this->cycle_({&sensor});
  this->a_.present = true;
  this->find_({&sensor});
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

// The next attempt reads the new resolution, but it is not in the EEPROM yet
TEST_F(LateSensor, ResolutionIsStoredAfterTheReadBackFailed) {
  this->a_.present = true;
  this->a_.resets_until_lost = 0;
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  EXPECT_EQ(this->a_.config, 0x1F);
  EXPECT_EQ(this->a_.eeprom_writes, 0u);
  this->a_.present = true;
  this->cycle_({&sensor});
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
  EXPECT_EQ(this->a_.eeprom_writes, 1u);
  EXPECT_EQ(this->a_.disturbed_eeprom, 0u);
  this->cycle_({&sensor});
  EXPECT_EQ(this->a_.eeprom_writes, 1u);
}

TEST_F(LateSensor, ResolutionIsStoredAfterTheCopyFailed) {
  TestSensor sensor(this->bus_);
  sensor.sensor.set_address(this->a_.address);
  this->boot_({&sensor});
  this->a_.present = true;
  this->a_.resets_until_lost = 1;
  this->cycle_({&sensor});
  EXPECT_EQ(this->a_.config, 0x1F);
  EXPECT_EQ(this->a_.eeprom_writes, 0u);
  EXPECT_EQ(sensor.publications, 1u);
  EXPECT_TRUE(std::isnan(sensor.sensor.state));
  EXPECT_TRUE(sensor.sensor.status_has_warning());
  this->a_.present = true;
  this->cycle_({&sensor});
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
  EXPECT_FALSE(sensor.sensor.status_has_warning());
  EXPECT_EQ(this->a_.eeprom_writes, 1u);
}

// Another sensor answers the bus reset, so the lost copy is not noticed at first. After the time for 9 bits, a sensor
// that is back at 12 bits still holds the previous value.
TEST_F(LateSensor, ResolutionIsSetAgainAfterThePowerWasLost) {
  this->a_.present = this->b_.present = true;
  this->a_.resets_until_lost = 1;
  TestSensor sensor(this->bus_);
  sensor.sensor.set_address(this->a_.address);
  this->boot_({&sensor});
  EXPECT_EQ(this->a_.eeprom_writes, 0u);
  this->a_.present = true;
  this->a_.config = this->a_.eeprom_config;
  this->cycle_({&sensor});
  EXPECT_EQ(sensor.publications, 1u);
  EXPECT_TRUE(std::isnan(sensor.sensor.state));
  EXPECT_TRUE(sensor.sensor.status_has_warning());
  this->cycle_({&sensor});
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
  EXPECT_FALSE(sensor.sensor.status_has_warning());
  EXPECT_EQ(this->a_.config, 0x1F);
  EXPECT_EQ(this->a_.eeprom_writes, 0u);
}

// It converts faster than expected, so the value is valid. The low bits are undefined at 9 bits.
TEST_F(LateSensor, LowerResolutionAfterThePowerWasLostStillGivesAValue) {
  this->a_.present = true;
  this->a_.raw |= 0x07;
  TestSensor sensor(this->bus_, 10);
  this->boot_({&sensor});
  this->a_.config = 0x1F;
  this->cycle_({&sensor});
  this->wait_(WAIT_10_BIT_MS - WAIT_9_BIT_MS);
  EXPECT_EQ(sensor.publications, 1u);
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
  this->cycle_({&sensor});
  EXPECT_EQ(this->a_.config, 0x3F);
}

struct ResolutionCase {
  uint8_t resolution;
  uint8_t config;
  float celsius;  ///< 0x0AF with the undefined low bits cleared
};

class ResolutionBits : public LateSensor, public ::testing::WithParamInterface<ResolutionCase> {};

TEST_P(ResolutionBits, WritesTheConfigurationAndClearsTheUndefinedBits) {
  const auto &param = GetParam();
  this->a_.present = true;
  this->a_.raw = 0x0AF;
  TestSensor sensor(this->bus_, param.resolution);
  this->boot_({&sensor});
  EXPECT_EQ(this->a_.config, param.config);
  sensor.sensor.update();
  for (const uint32_t wait : {EEPROM_WAIT_MS, WAIT_12_BIT_MS})
    this->wait_(wait);
  EXPECT_FLOAT_EQ(sensor.sensor.state, param.celsius);
}

INSTANTIATE_TEST_SUITE_P(LateSensor, ResolutionBits,
                         ::testing::Values(ResolutionCase{9, 0x1F, 10.5f}, ResolutionCase{10, 0x3F, 10.75f},
                                           ResolutionCase{11, 0x5F, 10.875f}, ResolutionCase{12, 0x7F, 10.9375f}));

// The EEPROM wears out
TEST_F(LateSensor, ResolutionIsStoredOnlyOnceIfItIsLostAgainAndAgain) {
  this->a_.present = true;
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  for (int i = 0; i < 3; i++) {
    this->a_.config = 0x7F;
    this->cycle_({&sensor});
    EXPECT_TRUE(std::isnan(sensor.sensor.state));
    this->cycle_({&sensor});
    EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
    EXPECT_EQ(this->a_.config, 0x1F);
  }
  EXPECT_EQ(this->a_.eeprom_writes, 1u);
}

TEST_F(LateSensor, UpdateRightAfterSetupWaitsForTheEeprom) {
  this->a_.present = true;
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  EXPECT_EQ(this->a_.eeprom_writes, 1u);
  this->cycle_({&sensor});
  EXPECT_EQ(this->a_.disturbed_eeprom, 0u);
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
}

TEST_F(LateSensor, SecondUpdateWaitsForTheEeprom) {
  TestSensor sensor(this->bus_);
  sensor.sensor.set_address(this->a_.address);
  this->boot_({&sensor});
  this->a_.present = true;
  sensor.sensor.update();
  EXPECT_EQ(this->a_.eeprom_writes, 1u);
  this->cycle_({&sensor});
  EXPECT_EQ(this->a_.disturbed_eeprom, 0u);
  EXPECT_EQ(this->a_.conversions, 1u);
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
}

TEST_F(LateSensor, LostWriteOfTheResolutionIsTriedAgain) {
  this->a_.present = true;
  this->a_.lost_writes = 1;
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  EXPECT_EQ(this->a_.config, 0x7F);
  this->cycle_({&sensor});
  EXPECT_EQ(sensor.publications, 1u);
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
  EXPECT_EQ(this->a_.config, 0x1F);
  EXPECT_EQ(this->a_.eeprom_writes, 1u);
}

// The sensor stays at 12 bits, so a conversion takes longer than the update interval
TEST_F(LateSensor, UpdateDoesNotRestartAConversion) {
  this->a_.present = true;
  this->a_.writable = 0;
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  for (int i = 0; i < 2; i++) {
    sensor.sensor.update();
    App.scheduler.call(millis());
    this->wait_(WAIT_12_BIT_MS / 2 + 10);
  }
  EXPECT_EQ(this->a_.conversions, 1u);
  EXPECT_EQ(sensor.publications, 1u);
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
}

// Such a sensor converts at its own resolution. After the time for 9 bits it still holds the previous value.
TEST_F(LateSensor, SensorThatIgnoresTheResolutionGetsTheTimeItNeeds) {
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  this->a_.present = true;
  this->a_.writable = 0;
  this->find_({&sensor});
  this->cycle_({&sensor});
  EXPECT_EQ(sensor.publications, 2u);  // NaN from before it was found and after the first attempt
  this->wait_(WAIT_12_BIT_MS);
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
  EXPECT_EQ(this->a_.eeprom_writes, 0u);
}

// A DS18S20 has no resolution setting, so a lower configured one must not shorten its wait
TEST_F(LateSensor, Ds18s20WaitsTheFullConversionTime) {
  FakeDS18B20 ds18s20{0x03, 10.0f, 0x10};
  this->bus_.devices = {&ds18s20};
  TestSensor sensor(this->bus_);  // 9 bits
  sensor.sensor.set_address(ds18s20.address);
  this->boot_({&sensor});
  {
    LoopBlockingGuard guard{nullptr, nullptr, this->now_ += 1000};
    sensor.sensor.update();
  }
  const unsigned publications = sensor.publications;
  this->wait_(WAIT_9_BIT_MS + 10);
  EXPECT_EQ(sensor.publications, publications);
  this->wait_(WAIT_12_BIT_MS);
  EXPECT_EQ(sensor.publications, publications + 1);
}

// The bus is back when the conversion would be read, but no conversion ran: the old value must not be published
TEST_F(LateSensor, ConversionThatDidNotStartPublishesNan) {
  TestSensor sensor(this->bus_);
  sensor.sensor.set_address(this->a_.address);
  this->a_.present = true;
  this->boot_({&sensor});
  this->cycle_({&sensor});
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
  const unsigned conversions = this->a_.conversions;
  this->a_.present = false;
  {
    LoopBlockingGuard guard{nullptr, nullptr, this->now_ += 1000};
    sensor.sensor.update();
  }
  this->a_.present = true;
  this->wait_(WAIT_12_BIT_MS);
  EXPECT_TRUE(std::isnan(sensor.sensor.state));
  EXPECT_TRUE(sensor.sensor.status_has_warning());
  EXPECT_EQ(this->a_.conversions, conversions);
}

// The low bits of a DS1825 are address pins
TEST_F(LateSensor, OnlyTheResolutionBitsHaveToMatch) {
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  this->a_.present = true;
  this->a_.config = 0x60;
  this->a_.writable = 0x60;
  this->find_({&sensor});
  EXPECT_EQ(this->a_.config, 0x00);
  EXPECT_EQ(this->a_.eeprom_writes, 1u);
}

TEST_F(LateSensor, OtherConfigurationBitsDoNotCauseAWrite) {
  this->a_.present = true;
  this->a_.config = 0x00;
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  EXPECT_EQ(this->a_.config, 0x00);
  EXPECT_EQ(this->a_.eeprom_writes, 0u);
}

// The checksum of zeros is zero, so they look valid: 0 degrees at 9 bits
TEST_F(LateSensor, ZerosAreNotAnAnswer) {
  this->a_.present = true;
  this->a_.reads_zeros = true;
  TestSensor sensor(this->bus_);
  this->boot_({&sensor});
  this->cycle_({&sensor});
  EXPECT_EQ(sensor.publications, 1u);
  EXPECT_TRUE(std::isnan(sensor.sensor.state));
  this->a_.reads_zeros = false;
  this->cycle_({&sensor});
  EXPECT_FLOAT_EQ(sensor.sensor.state, 10.0f);
  EXPECT_EQ(this->a_.config, 0x1F);
}

TEST_F(LateSensor, AllSensorsOfABusShareOneSearchPerInterval) {
  TestSensor first(this->bus_), second(this->bus_);
  first.sensor.set_index(0);
  second.sensor.set_index(1);
  this->boot_({&first, &second});
  this->cycle_({&first, &second});
  EXPECT_EQ(this->bus_.searches, 1u);
  this->cycle_({&first, &second}, FakeBus::SEARCH_AGAIN_INTERVAL_MS - 1);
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
  this->find_({&first, &second});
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

}  // namespace esphome::dallas_temp::testing
