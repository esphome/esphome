#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <vector>

#include "esphome/components/dallas_temp/dallas_temp.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::dallas_temp::testing {

static constexpr uint64_t ROM_A = 0x0000000000000128ULL;
static constexpr uint64_t ROM_B = 0x0000000000000228ULL;

/// A bus with one shared scratch pad that records strong pull-up and Convert T activity.
class RecordingBus final : public one_wire::OneWireBus {
 public:
  RecordingBus() {
    const uint16_t raw = 0x0190;  // 25.0 C
    const uint8_t bytes[8] = {
        static_cast<uint8_t>(raw), static_cast<uint8_t>(raw >> 8), 0x4B, 0x46, 0x1F, 0xFF, 0x00, 0x10};
    std::copy_n(bytes, 8, this->default_pad_.data());
    this->default_pad_[8] = crc8(this->default_pad_.data(), 8);
    this->pads_[ROM_A] = this->default_pad_;
    this->pads_[ROM_B] = this->default_pad_;
  }

  bool supports_strong_pullup() const override { return this->strong_pullup_supported; }
  bool enable_strong_pullup(bool enabled) override {
    if (!this->strong_pullup_supported || (enabled && this->fail_strong_pullup))
      return false;
    this->strong_pullup_active = enabled;
    return true;
  }

  void write8(uint8_t val) override {
    if (this->expect_rom_command_) {
      this->expect_rom_command_ = false;
      this->expect_address_ = val == 0x55;
      if (!this->expect_address_)
        this->command_(val);
      return;
    }
    if (this->expect_address_)
      return;  // the address arrives through write64()
    if (this->writing_scratch_) {
      auto &pad = this->pads_[this->last_address_];
      pad[2 + this->write_position_] = val;
      pad[8] = crc8(pad.data(), 8);
      if (++this->write_position_ == 3)
        this->writing_scratch_ = false;
      return;
    }
    this->command_(val);
  }
  void write64(uint64_t val) override {
    this->last_address_ = val;
    this->expect_address_ = false;
    this->pads_.try_emplace(val, this->default_pad_);
  }
  bool read8_checked(uint8_t &value) override {
    if (this->last_command == 0xB4 && this->fail_power_read_once) {
      this->fail_power_read_once = false;
      return false;
    }
    value = this->read8();
    return true;
  }
  uint8_t read8() override {
    if (this->last_command == 0xB4) {  // Read Power Supply: bit 0 = 0 parasite, 1 external supply
      if (this->report_external_once) {
        this->report_external_once = false;
        return 0xFF;
      }
      const bool external = std::find(this->external_roms.begin(), this->external_roms.end(), this->last_address_) !=
                            this->external_roms.end();
      return external ? 0xFF : 0xFE;
    }
    return this->pads_[this->last_address_][this->position_++ % 9];
  }
  uint64_t read64() override { return 0; }

  bool strong_pullup_supported{true};
  bool fail_strong_pullup{false};
  bool strong_pullup_active{false};
  bool fail_reset{false};
  bool report_external_once{false};
  bool fail_power_read_once{false};
  std::vector<uint64_t> external_roms;
  uint64_t last_address_{0};
  uint8_t last_command{0};
  int conversions{0};
  int conversions_with_pullup{0};
  int eeprom_copies{0};
  int eeprom_copies_with_pullup{0};
  int resets_while_pullup{0};
  int reset_calls{0};
  int power_queries{0};

 protected:
  void command_(uint8_t val) {
    this->last_command = val;
    this->position_ = 0;
    if (val == 0x44) {
      this->conversions++;
      if (this->strong_pullup_active)
        this->conversions_with_pullup++;
    }
    if (val == 0x4E) {
      this->writing_scratch_ = true;
      this->write_position_ = 0;
    }
    if (val == 0x48) {
      this->eeprom_copies++;
      if (this->strong_pullup_active)
        this->eeprom_copies_with_pullup++;
    }
    if (val == 0xB4)
      this->power_queries++;
  }
  int reset_int() override {
    this->reset_calls++;
    if (this->fail_reset)
      return 0;
    if (this->strong_pullup_active)
      this->resets_while_pullup++;
    this->position_ = 0;
    this->last_command = 0;
    this->expect_rom_command_ = true;
    this->expect_address_ = false;
    this->writing_scratch_ = false;
    return 1;
  }
  void reset_search() override {}
  uint64_t search_int() override { return 0; }

  std::array<uint8_t, 9> default_pad_{};
  std::map<uint64_t, std::array<uint8_t, 9>> pads_;
  size_t position_{0};
  bool expect_rom_command_{true};
  bool expect_address_{false};
  bool writing_scratch_{false};
  uint8_t write_position_{0};
};

class StrongPullup : public ::testing::Test {
 protected:
  void TearDown() override {
    App.scheduler.cancel_timeout(&this->sensor_a_, uint32_t{0});
    App.scheduler.cancel_timeout(&this->sensor_a_, 1);
    App.scheduler.cancel_timeout(&this->sensor_b_, uint32_t{0});
    App.scheduler.cancel_timeout(&this->sensor_b_, 1);
    App.scheduler.call(millis());
  }

  void setup_sensor_(DallasTemperatureSensor &sensor, uint64_t address, uint8_t resolution = 9) {
    sensor.set_one_wire_bus(&this->bus_);
    sensor.set_address(address);
    sensor.set_resolution(resolution);
    sensor.setup();
  }

  void wait_ms_(uint32_t ms) {
    delay(ms);
    App.scheduler.call(millis());
  }

  RecordingBus bus_;
  DallasTemperatureSensor sensor_a_;
  DallasTemperatureSensor sensor_b_;
};

TEST_F(StrongPullup, ParasiteSensorsConvertOneAtATimeWithStrongPullup) {
  this->setup_sensor_(this->sensor_a_, ROM_A);
  this->setup_sensor_(this->sensor_b_, ROM_B);

  this->sensor_a_.update();
  // The second sensor must not disturb the running conversion
  this->sensor_b_.update();
  EXPECT_EQ(this->bus_.conversions, 1);
  EXPECT_TRUE(this->bus_.strong_pullup_active);
  EXPECT_TRUE(this->bus_.is_reserved());

  // A finishes, then B gets its turn
  for (int i = 0; i < 3; i++)
    this->wait_ms_(120);

  EXPECT_EQ(this->bus_.conversions, 2);
  EXPECT_EQ(this->bus_.conversions_with_pullup, 2);
  EXPECT_EQ(this->bus_.resets_while_pullup, 0);
  EXPECT_FALSE(this->bus_.strong_pullup_active);
  EXPECT_FALSE(this->bus_.is_reserved());
  ASSERT_TRUE(this->sensor_a_.has_state());
  ASSERT_TRUE(this->sensor_b_.has_state());
  EXPECT_FLOAT_EQ(this->sensor_a_.state, 25.0f);
  EXPECT_FLOAT_EQ(this->sensor_b_.state, 25.0f);
}

TEST_F(StrongPullup, ExternallyPoweredSensorsConvertConcurrentlyWithoutStrongPullup) {
  this->bus_.external_roms = {ROM_A, ROM_B};
  this->setup_sensor_(this->sensor_a_, ROM_A);
  this->setup_sensor_(this->sensor_b_, ROM_B);

  this->sensor_a_.update();
  this->sensor_b_.update();
  // Both start right away, without a strong pull-up or a reservation
  EXPECT_EQ(this->bus_.conversions, 2);
  EXPECT_EQ(this->bus_.conversions_with_pullup, 0);
  EXPECT_FALSE(this->bus_.strong_pullup_active);
  EXPECT_FALSE(this->bus_.is_reserved());

  this->wait_ms_(120);

  ASSERT_TRUE(this->sensor_a_.has_state());
  ASSERT_TRUE(this->sensor_b_.has_state());
  EXPECT_FLOAT_EQ(this->sensor_a_.state, 25.0f);
  EXPECT_FLOAT_EQ(this->sensor_b_.state, 25.0f);
}

TEST_F(StrongPullup, BusWithoutStrongPullupStillReadsBothSensors) {
  this->bus_.strong_pullup_supported = false;
  this->setup_sensor_(this->sensor_a_, ROM_A);
  this->setup_sensor_(this->sensor_b_, ROM_B);

  this->sensor_a_.update();
  this->sensor_b_.update();
  EXPECT_EQ(this->bus_.conversions, 2);
  EXPECT_EQ(this->bus_.conversions_with_pullup, 0);
  EXPECT_EQ(this->bus_.power_queries, 0);  // no Read Power Supply reset on a bus without strong pull-up
  EXPECT_FALSE(this->bus_.is_reserved());

  this->wait_ms_(120);

  ASSERT_TRUE(this->sensor_a_.has_state());
  ASSERT_TRUE(this->sensor_b_.has_state());
  EXPECT_FLOAT_EQ(this->sensor_a_.state, 25.0f);
  EXPECT_FLOAT_EQ(this->sensor_b_.state, 25.0f);
}

TEST_F(StrongPullup, FailedPowerQueryPublishesNanAndDoesNotRetryInALoop) {
  this->setup_sensor_(this->sensor_a_, ROM_A);
  this->bus_.fail_reset = true;

  this->sensor_a_.update();
  ASSERT_TRUE(this->sensor_a_.has_state());
  EXPECT_TRUE(std::isnan(this->sensor_a_.state));
  EXPECT_TRUE(this->sensor_a_.status_has_warning());
  EXPECT_EQ(this->bus_.conversions, 0);

  // A failed reset ends this update; there is no 50 ms retry hammering the bus
  const int resets = this->bus_.reset_calls;
  this->wait_ms_(200);
  EXPECT_EQ(this->bus_.reset_calls, resets);
  EXPECT_FALSE(this->bus_.is_reserved());
}

TEST_F(StrongPullup, ExternalReadoutWaitsForParasiteConversion) {
  // A (external, 9 bit) starts first; B (parasite, 12 bit) reserves the bus afterwards.
  this->bus_.external_roms = {ROM_A};
  this->setup_sensor_(this->sensor_a_, ROM_A, 9);
  this->setup_sensor_(this->sensor_b_, ROM_B, 12);

  this->sensor_a_.update();
  EXPECT_EQ(this->bus_.conversions, 1);
  EXPECT_FALSE(this->bus_.is_reserved());

  this->sensor_b_.update();
  EXPECT_EQ(this->bus_.conversions, 2);
  EXPECT_TRUE(this->bus_.is_reserved());
  EXPECT_TRUE(this->bus_.strong_pullup_active);

  // A's readout is due at 94 ms while B holds the strong pull-up for 750 ms; it must wait.
  for (int i = 0; i < 9; i++)
    this->wait_ms_(120);

  EXPECT_EQ(this->bus_.resets_while_pullup, 0);
  EXPECT_FALSE(this->bus_.strong_pullup_active);
  EXPECT_FALSE(this->bus_.is_reserved());
  ASSERT_TRUE(this->sensor_a_.has_state());
  ASSERT_TRUE(this->sensor_b_.has_state());
  EXPECT_FLOAT_EQ(this->sensor_a_.state, 25.0f);
  EXPECT_FLOAT_EQ(this->sensor_b_.state, 25.0f);
}

TEST_F(StrongPullup, StrongPullupFailurePublishesNanAndReleasesBus) {
  this->bus_.fail_strong_pullup = true;
  this->setup_sensor_(this->sensor_a_, ROM_A);

  this->sensor_a_.update();
  EXPECT_EQ(this->bus_.conversions, 0);
  EXPECT_FALSE(this->bus_.strong_pullup_active);
  EXPECT_FALSE(this->bus_.is_reserved());
  ASSERT_TRUE(this->sensor_a_.has_state());
  EXPECT_TRUE(std::isnan(this->sensor_a_.state));
  EXPECT_TRUE(this->sensor_a_.status_has_warning());

  // Once the strong pull-up works again the next update measures normally
  this->bus_.fail_strong_pullup = false;
  this->sensor_a_.update();
  EXPECT_EQ(this->bus_.conversions, 1);
  EXPECT_TRUE(this->bus_.strong_pullup_active);
  this->wait_ms_(120);
  EXPECT_FLOAT_EQ(this->sensor_a_.state, 25.0f);
  EXPECT_FALSE(this->bus_.is_reserved());
}

TEST_F(StrongPullup, ParasiteCopyScratchpadAtSetupUsesStrongPullup) {
  this->setup_sensor_(this->sensor_a_, ROM_A, 12);
  EXPECT_EQ(this->bus_.eeprom_copies, 1);
  EXPECT_EQ(this->bus_.eeprom_copies_with_pullup, 1);
  EXPECT_FALSE(this->bus_.strong_pullup_active);
  EXPECT_FALSE(this->bus_.is_reserved());
  EXPECT_EQ(this->bus_.resets_while_pullup, 0);
}

TEST_F(StrongPullup, ExternalCopyScratchpadDoesNotUseStrongPullup) {
  this->bus_.external_roms = {ROM_A};
  this->setup_sensor_(this->sensor_a_, ROM_A, 12);
  EXPECT_EQ(this->bus_.eeprom_copies, 1);
  EXPECT_EQ(this->bus_.eeprom_copies_with_pullup, 0);
  EXPECT_FALSE(this->bus_.strong_pullup_active);
  EXPECT_FALSE(this->bus_.is_reserved());
}

TEST_F(StrongPullup, ParasiteCopyScratchpadDuringUpdateUsesStrongPullupAndConverts) {
  this->bus_.fail_strong_pullup = true;
  this->setup_sensor_(this->sensor_a_, ROM_A, 12);
  EXPECT_EQ(this->bus_.eeprom_copies, 0);
  EXPECT_TRUE(this->sensor_a_.status_has_warning());
  EXPECT_FALSE(this->bus_.is_reserved());

  this->bus_.fail_strong_pullup = false;
  this->sensor_a_.update();
  EXPECT_EQ(this->bus_.eeprom_copies, 1);
  EXPECT_EQ(this->bus_.eeprom_copies_with_pullup, 1);
  EXPECT_TRUE(this->bus_.strong_pullup_active);
  EXPECT_TRUE(this->bus_.is_reserved());

  // After the 20 ms EEPROM write the copy releases the bus and the conversion takes it with its own strong pull-up.
  this->wait_ms_(25);
  EXPECT_EQ(this->bus_.conversions, 1);
  EXPECT_EQ(this->bus_.conversions_with_pullup, 1);
  EXPECT_TRUE(this->bus_.strong_pullup_active);
  EXPECT_TRUE(this->bus_.is_reserved());

  this->wait_ms_(800);
  EXPECT_EQ(this->bus_.resets_while_pullup, 0);
  EXPECT_FALSE(this->bus_.strong_pullup_active);
  EXPECT_FALSE(this->bus_.is_reserved());
  ASSERT_TRUE(this->sensor_a_.has_state());
  EXPECT_FLOAT_EQ(this->sensor_a_.state, 25.0f);
}

TEST_F(StrongPullup, FailedPowerReadPublishesNanAndDoesNotConvert) {
  this->setup_sensor_(this->sensor_a_, ROM_A, 9);
  this->bus_.fail_power_read_once = true;

  this->sensor_a_.update();
  ASSERT_TRUE(this->sensor_a_.has_state());
  EXPECT_TRUE(std::isnan(this->sensor_a_.state));
  EXPECT_TRUE(this->sensor_a_.status_has_warning());
  EXPECT_EQ(this->bus_.conversions, 0);

  // The error was not cached: the next update detects parasite power and uses the strong pull-up.
  this->sensor_a_.update();
  EXPECT_EQ(this->bus_.conversions, 1);
  EXPECT_EQ(this->bus_.conversions_with_pullup, 1);
  EXPECT_TRUE(this->bus_.strong_pullup_active);
  this->wait_ms_(120);
  EXPECT_FLOAT_EQ(this->sensor_a_.state, 25.0f);
  EXPECT_FALSE(this->bus_.strong_pullup_active);
  EXPECT_FALSE(this->bus_.is_reserved());
}

TEST_F(StrongPullup, FirstUpdateAfterSetupCopyQueriesPowerAgain) {
  // The power query during setup reports external once, so the setup copy runs without strong pull-up.
  this->bus_.report_external_once = true;
  this->setup_sensor_(this->sensor_a_, ROM_A, 12);
  EXPECT_EQ(this->bus_.eeprom_copies, 1);
  EXPECT_EQ(this->bus_.eeprom_copies_with_pullup, 0);
  EXPECT_FALSE(this->bus_.strong_pullup_active);

  // The first update waits for the copy, then asks again and converts with the strong pull-up.
  this->sensor_a_.update();
  EXPECT_EQ(this->bus_.conversions, 0);
  this->wait_ms_(25);
  EXPECT_EQ(this->bus_.conversions, 1);
  EXPECT_EQ(this->bus_.conversions_with_pullup, 1);
  EXPECT_TRUE(this->bus_.strong_pullup_active);
  EXPECT_TRUE(this->bus_.is_reserved());

  this->wait_ms_(800);
  EXPECT_EQ(this->bus_.resets_while_pullup, 0);
  EXPECT_FALSE(this->bus_.strong_pullup_active);
  EXPECT_FALSE(this->bus_.is_reserved());
  ASSERT_TRUE(this->sensor_a_.has_state());
  EXPECT_FLOAT_EQ(this->sensor_a_.state, 25.0f);
}

TEST_F(StrongPullup, ParasiteSensorWithOnValueUpdateDoesNotStarveOthers) {
  this->setup_sensor_(this->sensor_a_, ROM_A, 9);
  this->setup_sensor_(this->sensor_b_, ROM_B, 9);
  int a_publications = 0;
  int b_publications = 0;
  this->sensor_a_.add_on_state_callback([&](float) {
    a_publications++;
    this->sensor_a_.update();
  });
  this->sensor_b_.add_on_state_callback([&](float) { b_publications++; });

  this->sensor_a_.update();
  // B polls every 20 ms, and A asks for a new conversion as soon as its value arrives.
  for (int i = 0; i < 100; i++) {
    this->sensor_b_.update();
    this->wait_ms_(20);
  }

  EXPECT_GE(a_publications, 5);
  EXPECT_GE(b_publications, 5);
  EXPECT_EQ(this->bus_.resets_while_pullup, 0);
}

TEST_F(StrongPullup, CooldownSurvivesLongGapAndMillisWrap) {
  this->setup_sensor_(this->sensor_a_, ROM_A, 9);
  this->sensor_a_.update();
  this->wait_ms_(120);
  ASSERT_TRUE(this->sensor_a_.has_state());
  EXPECT_FLOAT_EQ(this->sensor_a_.state, 25.0f);
  EXPECT_FALSE(this->bus_.is_reserved());

  // A poll that is very late (for example update_interval: never) must not turn the unsigned cooldown
  // into a signed negative delay. Past the signed 32-bit boundary used to delay the next reading by days.
  delay(0x80000000u);

  this->sensor_a_.update();
  EXPECT_EQ(this->bus_.conversions, 2);
  EXPECT_TRUE(this->bus_.strong_pullup_active);
  this->wait_ms_(120);
  EXPECT_FLOAT_EQ(this->sensor_a_.state, 25.0f);
  EXPECT_FALSE(this->bus_.is_reserved());
}

TEST_F(StrongPullup, SetupWaitsWhileBusReserved) {
  ASSERT_TRUE(this->bus_.try_reserve());
  this->setup_sensor_(this->sensor_a_, ROM_A, 12);
  EXPECT_EQ(this->bus_.eeprom_copies, 0);
  EXPECT_EQ(this->bus_.conversions, 0);
  EXPECT_TRUE(this->bus_.is_reserved());

  this->bus_.release_reservation();
  this->sensor_a_.update();
  EXPECT_EQ(this->bus_.eeprom_copies, 1);
  EXPECT_EQ(this->bus_.eeprom_copies_with_pullup, 1);
  EXPECT_TRUE(this->bus_.is_reserved());

  this->wait_ms_(25);
  EXPECT_EQ(this->bus_.conversions, 1);
  EXPECT_EQ(this->bus_.conversions_with_pullup, 1);
  this->wait_ms_(800);
  EXPECT_EQ(this->bus_.resets_while_pullup, 0);
  EXPECT_FALSE(this->bus_.is_reserved());
  EXPECT_FALSE(this->bus_.strong_pullup_active);
  ASSERT_TRUE(this->sensor_a_.has_state());
  EXPECT_FLOAT_EQ(this->sensor_a_.state, 25.0f);
}

}  // namespace esphome::dallas_temp::testing
