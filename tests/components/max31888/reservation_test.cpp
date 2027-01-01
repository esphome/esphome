#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/max31888/max31888.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::max31888::testing {

static constexpr uint64_t ROM = 0x0000000000000054ULL;
static constexpr int16_t RAW = 5000;  // 25.0 C at 0.005 C per LSB

class FakeOneWireBus final : public one_wire::OneWireBus {
 public:
  bool supports_strong_pullup() const override { return true; }
  bool enable_strong_pullup(bool enabled) override {
    this->strong_pullup_active = enabled;
    return true;
  }

  void write8(uint8_t val) override {
    this->bus_ops++;
    if (this->expect_rom_) {
      this->expect_rom_ = false;
      this->expecting_address_ = val == 0x55;
      if (!this->expecting_address_)
        this->start_command_(val);
      return;
    }
    if (this->expecting_address_)
      return;
    if (this->command_ == 0x33 && this->parameter_count_ < 2) {
      this->frame_[1 + this->parameter_count_++] = val;
      if (this->parameter_count_ == 2) {
        this->frame_[3] = static_cast<uint8_t>(RAW >> 8);
        this->frame_[4] = static_cast<uint8_t>(RAW);
        const uint16_t crc = crc16(this->frame_, 5, 0, 0xa001, false, true);
        this->frame_[5] = static_cast<uint8_t>(crc);
        this->frame_[6] = static_cast<uint8_t>(crc >> 8);
      }
      return;
    }
    this->start_command_(val);
  }
  void write64(uint64_t) override {
    this->bus_ops++;
    this->expecting_address_ = false;
  }
  uint8_t read8() override {
    this->bus_ops++;
    if (this->command_ == 0x44 || this->command_ == 0x82) {
      const uint16_t crc = crc16(&this->command_, 1, 0, 0xa001, false, true);
      const uint8_t bytes[2] = {static_cast<uint8_t>(crc), static_cast<uint8_t>(crc >> 8)};
      return bytes[this->read_index_++ & 1];
    }
    return this->frame_[3 + this->read_index_++];
  }
  uint64_t read64() override { return 0; }

  bool strong_pullup_active{false};
  unsigned start_commands{0};
  unsigned read_commands{0};
  unsigned bus_ops{0};

 protected:
  void start_command_(uint8_t val) {
    this->command_ = val;
    this->read_index_ = 0;
    this->parameter_count_ = 0;
    if (val == 0x44)
      this->start_commands++;
    if (val == 0x33) {
      this->read_commands++;
      this->frame_[0] = val;
    }
  }
  int reset_int() override {
    this->bus_ops++;
    this->expect_rom_ = true;
    this->expecting_address_ = false;
    this->command_ = 0;
    this->read_index_ = 0;
    return 1;
  }
  void reset_search() override {}
  uint64_t search_int() override { return 0; }

  bool expect_rom_{true};
  bool expecting_address_{false};
  uint8_t command_{0};
  uint8_t frame_[7]{};
  uint8_t parameter_count_{0};
  uint8_t read_index_{0};
};

class Max31888Reservation : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sensor_.set_one_wire_bus(&this->bus_);
    this->sensor_.set_address(ROM);
    this->sensor_.setup();
    ASSERT_FALSE(this->sensor_.is_failed());
    this->bus_.bus_ops = 0;
    this->bus_.start_commands = 0;
    this->bus_.read_commands = 0;
  }

  void TearDown() override {
    App.scheduler.cancel_timeout(&this->sensor_, uint32_t{0});
    App.scheduler.cancel_timeout(&this->sensor_, uint32_t{1});
    App.scheduler.call(millis());
  }

  void wait_ms_(uint32_t ms) {
    delay(ms);
    App.scheduler.call(millis());
  }

  FakeOneWireBus bus_;
  MAX31888Sensor sensor_;
};

TEST_F(Max31888Reservation, UpdateWaitsWhileBusReserved) {
  ASSERT_TRUE(this->bus_.try_reserve());
  this->sensor_.update();
  EXPECT_EQ(this->bus_.start_commands, 0);
  EXPECT_EQ(this->bus_.bus_ops, 0);

  this->bus_.release_reservation();
  this->wait_ms_(60);
  EXPECT_EQ(this->bus_.start_commands, 1);

  this->wait_ms_(25);
  ASSERT_TRUE(this->sensor_.has_state());
  EXPECT_FLOAT_EQ(this->sensor_.state, 25.0f);
  EXPECT_EQ(this->bus_.read_commands, 1);
}

TEST_F(Max31888Reservation, ReadoutWaitsWhileBusReserved) {
  this->sensor_.update();
  ASSERT_EQ(this->bus_.start_commands, 1);
  ASSERT_TRUE(this->bus_.try_reserve());

  this->wait_ms_(25);
  EXPECT_FALSE(this->sensor_.has_state());
  EXPECT_EQ(this->bus_.read_commands, 0);
  const unsigned ops = this->bus_.bus_ops;
  this->wait_ms_(60);
  EXPECT_FALSE(this->sensor_.has_state());
  EXPECT_EQ(this->bus_.read_commands, 0);
  EXPECT_EQ(this->bus_.bus_ops, ops);

  this->bus_.release_reservation();
  this->wait_ms_(55);
  EXPECT_EQ(this->bus_.read_commands, 1);
  ASSERT_TRUE(this->sensor_.has_state());
  EXPECT_FLOAT_EQ(this->sensor_.state, 25.0f);
}

}  // namespace esphome::max31888::testing
