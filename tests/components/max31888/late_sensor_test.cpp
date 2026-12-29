// Sensors that are missing at boot and appear later.

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <vector>

#include "esphome/components/max31888/max31888.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::max31888::testing {

static constexpr uint32_t SEARCH_INTERVAL_MS = 30000;  // Mirrors the bus
static constexpr uint32_t TIMER_WAIT_MS = 30;          // Longer than each wait of the driver

/// One device that can be plugged and unplugged.
class FakeBus final : public one_wire::OneWireBus {
 public:
  FakeBus() {
    const uint8_t rom[7] = {0x54, 0x01};
    this->address = rom[0] | (uint64_t{rom[1]} << 8) | (uint64_t{crc8(rom, 7)} << 56);
  }

  uint64_t address;
  bool present{false};
  bool bad_checksum{false};
  int16_t raw{5000};  // 25 degrees
  unsigned soft_resets{0};
  unsigned conversions{0};
  unsigned searches{0};

  void write8(uint8_t val) override {
    if (!this->selected_)
      return;
    this->frame_.push_back(val);
    if (this->frame_.size() == 1 && val == 0x82)
      this->soft_resets++;
    if (this->frame_.size() == 1 && val == 0x44)
      this->conversions++;
    if (this->frame_.size() == 3) {
      this->frame_.push_back(static_cast<uint16_t>(this->raw) >> 8);
      this->frame_.push_back(static_cast<uint16_t>(this->raw) & 0xFF);
      this->position_ = 3;
      this->append_crc_();
    } else {
      this->position_ = 1;
    }
  }
  void write64(uint64_t val) override { this->selected_ = this->present && val == this->address; }
  uint8_t read8() override {
    if (!this->selected_)
      return 0xFF;
    if (this->frame_.size() == 1)
      this->append_crc_();
    return this->position_ < this->frame_.size() ? this->frame_[this->position_++] : 0xFF;
  }
  uint64_t read64() override { return 0; }

 protected:
  int reset_int() override {
    this->frame_.clear();
    this->selected_ = false;
    return this->present ? 1 : 0;
  }
  void reset_search() override {
    this->searches++;
    this->search_done_ = false;
  }
  uint64_t search_int() override {
    if (!this->present || this->search_done_)
      return 0;
    this->search_done_ = true;
    return this->address;
  }
  void append_crc_() {
    const uint16_t crc = crc16(this->frame_.data(), this->frame_.size(), 0, 0xa001, false, true);
    this->frame_.push_back((crc & 0xFF) ^ (this->bad_checksum ? 0xFF : 0));
    this->frame_.push_back(crc >> 8);
  }

  std::vector<uint8_t> frame_;
  size_t position_{0};
  bool selected_{false};
  bool search_done_{false};
};

class LateMAX31888 : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sensor_.set_one_wire_bus(&this->bus_);
    this->sensor_.add_on_state_callback([this](float) { this->publications_++; });
  }
  void TearDown() override {
    App.scheduler.cancel_timeout(&this->sensor_, uint32_t{0});
    App.scheduler.call(millis());
  }

  void boot_() {
    this->bus_.search();
    this->sensor_.setup();
    this->bus_.searches = 0;
  }
  void cycle_(uint32_t after_ms = SEARCH_INTERVAL_MS) {
    this->now_ += after_ms;
    {
      LoopBlockingGuard guard{nullptr, nullptr, this->now_};
      this->sensor_.update();
    }
    for (int loop = 0; this->bus_.is_searching() && loop < 100; loop++)
      App.scheduler.call(millis());
    for (int i = 0; i < 2; i++) {
      App.scheduler.call(millis());
      delay(TIMER_WAIT_MS);
      App.scheduler.call(millis());
    }
  }

  FakeBus bus_;
  MAX31888Sensor sensor_;
  unsigned publications_{0};
  uint32_t now_{100000};
};

TEST_F(LateMAX31888, PresentAtBoot) {
  this->bus_.present = true;
  this->boot_();
  this->cycle_();
  EXPECT_FLOAT_EQ(this->sensor_.state, 25.0f);
  EXPECT_EQ(this->bus_.soft_resets, 1u);
  EXPECT_EQ(this->bus_.searches, 0u);
}

TEST_F(LateMAX31888, MissingSensorPublishesNanAndSharesTheSearchLimit) {
  this->boot_();
  this->cycle_();
  this->cycle_(1000);
  EXPECT_EQ(this->publications_, 2u);
  EXPECT_TRUE(std::isnan(this->sensor_.state));
  EXPECT_TRUE(this->sensor_.status_has_warning());
  EXPECT_EQ(this->bus_.searches, 1u);
}

// As with on_value and component.update. Without the limit here it would never return.
TEST_F(LateMAX31888, UpdateFromAnAutomationDoesNotRecurse) {
  this->sensor_.add_on_state_callback([this](float) {
    if (this->publications_ < 5)
      this->sensor_.update();
  });
  this->boot_();
  this->sensor_.update();
  EXPECT_EQ(this->publications_, 1u);
  this->sensor_.set_address(this->bus_.address);
  this->sensor_.update();
  EXPECT_EQ(this->publications_, 2u);
}

TEST_F(LateMAX31888, UpdateDoesNotRestartAConversion) {
  this->bus_.present = true;
  this->boot_();
  this->sensor_.update();
  this->cycle_();
  EXPECT_EQ(this->bus_.conversions, 1u);
  EXPECT_EQ(this->publications_, 1u);
  EXPECT_FLOAT_EQ(this->sensor_.state, 25.0f);
}

TEST_F(LateMAX31888, FoundLater) {
  this->boot_();
  this->cycle_();
  this->bus_.present = true;
  this->cycle_();  // Starts the search
  this->cycle_(1000);
  EXPECT_FLOAT_EQ(this->sensor_.state, 25.0f);
  EXPECT_FALSE(this->sensor_.status_has_warning());
  EXPECT_EQ(this->bus_.soft_resets, 1u);
}

TEST_F(LateMAX31888, FixedAddressIsNotGivenUp) {
  this->sensor_.set_address(this->bus_.address);
  this->boot_();
  EXPECT_FALSE(this->sensor_.is_failed());
  this->cycle_();
  EXPECT_TRUE(std::isnan(this->sensor_.state));
  this->bus_.present = true;
  this->cycle_();
  EXPECT_FLOAT_EQ(this->sensor_.state, 25.0f);
  EXPECT_EQ(this->bus_.soft_resets, 1u);
  EXPECT_EQ(this->bus_.searches, 0u);
}

TEST_F(LateMAX31888, BadChecksumAtBootIsNotFinal) {
  this->bus_.present = true;
  this->bus_.bad_checksum = true;
  this->boot_();
  EXPECT_FALSE(this->sensor_.is_failed());
  this->bus_.bad_checksum = false;
  this->cycle_();
  EXPECT_FLOAT_EQ(this->sensor_.state, 25.0f);
  EXPECT_EQ(this->bus_.soft_resets, 2u);
}

TEST_F(LateMAX31888, DropoutWhileRunning) {
  this->bus_.present = true;
  this->boot_();
  this->cycle_();
  this->bus_.present = false;
  this->cycle_();
  EXPECT_TRUE(std::isnan(this->sensor_.state));
  this->bus_.present = true;
  this->cycle_();
  EXPECT_FLOAT_EQ(this->sensor_.state, 25.0f);
}

}  // namespace esphome::max31888::testing
