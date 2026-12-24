// OneWireBus::search_again(): what a later search may change in the device list.
// OneWireDevice::find_late_address_(): which device a sensor takes from it.

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "esphome/components/logger/logger.h"
#include "esphome/components/one_wire/one_wire.h"
#include "esphome/components/one_wire/one_wire_bus.h"
#include "esphome/core/helpers.h"

namespace esphome::one_wire::testing {

using Devices = std::vector<uint64_t>;

static uint64_t rom(uint8_t serial) {
  const uint8_t bytes[7] = {0x28, serial};
  return bytes[0] | (uint64_t{serial} << 8) | (uint64_t{crc8(bytes, 7)} << 56);
}

/// Answers a search with a list, in the order given.
class ListBus final : public OneWireBus {
 public:
  Devices answers;
  size_t resets_until_failure{SIZE_MAX};
  size_t aborts_after{0};  ///< One search ends after this many devices, as if a bit was lost

  size_t capacity() const { return this->devices_.capacity(); }

  void write8(uint8_t val) override {}
  void write64(uint64_t val) override {}
  uint8_t read8() override { return 0xFF; }
  uint64_t read64() override { return 0; }

 protected:
  int reset_int() override {
    if (this->answers.empty() || this->resets_until_failure == 0)
      return 0;
    this->resets_until_failure--;
    return 1;
  }
  void reset_search() override { this->position_ = 0; }
  uint64_t search_int() override {
    if (this->aborts_after != 0 && this->position_ == this->aborts_after) {
      this->aborts_after = 0;
      return 0;
    }
    return this->position_ < this->answers.size() ? this->answers[this->position_++] : 0;
  }

  size_t position_{0};
};

class SearchAgain : public ::testing::Test {
 protected:
  void boot_(const Devices &found) {
    this->bus_.answers = found;
    this->bus_.search();
    this->bus_.reserve_devices(4);
  }
  void search_again_(const Devices &found) {
    this->bus_.answers = found;
    this->bus_.search_again(100000);
  }
  ListBus bus_;
};

TEST_F(SearchAgain, AddsDevicesBehindTheKnownOnes) {
  this->boot_({rom(1)});
  this->search_again_({rom(1), rom(2), rom(3)});
  EXPECT_EQ(this->bus_.get_devices(), (Devices{rom(1), rom(2), rom(3)}));
}

TEST_F(SearchAgain, KeepsTheListWhenADeviceSortsBeforeAKnownOne) {
  this->boot_({rom(1), rom(3)});
  this->search_again_({rom(1), rom(2), rom(3)});
  EXPECT_EQ(this->bus_.get_devices(), (Devices{rom(1), rom(3)}));
}

TEST_F(SearchAgain, KeepsTheListWhenAKnownDeviceIsMissing) {
  this->boot_({rom(1), rom(2)});
  this->search_again_({rom(1)});
  EXPECT_EQ(this->bus_.get_devices(), (Devices{rom(1), rom(2)}));
}

TEST_F(SearchAgain, KeepsTheListWhenNothingAnswers) {
  this->boot_({rom(1), rom(2)});
  this->search_again_({});
  EXPECT_EQ(this->bus_.get_devices(), (Devices{rom(1), rom(2)}));
}

// The bad address may be a real device, and the ones behind it would get the wrong index
TEST_F(SearchAgain, DropsTheResultAfterABadChecksum) {
  this->boot_({rom(1)});
  this->search_again_({rom(1), rom(2), rom(3) ^ 0x100, rom(4)});
  EXPECT_EQ(this->bus_.get_devices(), (Devices{rom(1)}));
}

TEST_F(SearchAgain, DropsTheResultWhenTheBusFailsMidway) {
  this->boot_({rom(1)});
  this->bus_.resets_until_failure = 2;
  this->search_again_({rom(1), rom(2), rom(3)});
  EXPECT_EQ(this->bus_.get_devices(), (Devices{rom(1)}));
}

// A bus reports a lost bit like the end of the search. A sensor without an index would take rom(1) as the only one.
TEST_F(SearchAgain, DropsTheResultWhenASearchEndsEarly) {
  this->boot_({});
  this->bus_.aborts_after = 1;
  this->search_again_({rom(1), rom(2)});
  EXPECT_TRUE(this->bus_.get_devices().empty());
}

TEST_F(SearchAgain, NeverGrowsTheReservedMemory) {
  this->boot_({});
  const size_t capacity = this->bus_.capacity();
  this->search_again_({rom(1), rom(2), rom(3), rom(4), rom(5), rom(6)});
  EXPECT_EQ(this->bus_.capacity(), capacity);
  EXPECT_EQ(this->bus_.get_devices().size(), capacity);
}

TEST_F(SearchAgain, RunsOncePerInterval) {
  this->boot_({});
  this->search_again_({});
  this->search_again_({rom(1)});
  EXPECT_TRUE(this->bus_.get_devices().empty());
}

class LateDevice final : public OneWireDevice {
 public:
  explicit LateDevice(OneWireBus &bus) { this->set_one_wire_bus(&bus); }
  uint64_t address() const { return this->address_; }
  using OneWireDevice::check_address_or_index_;
  using OneWireDevice::find_late_address_;
};

class FindLateAddress : public ::testing::Test {
 protected:
  void boot_(const Devices &found) {
    this->bus_.answers = found;
    this->bus_.search();
  }
  // Returns what the failed attempt logged. The test logger only prints while it has a baud rate.
  std::string log_of_failure_(LateDevice &device) {
    const uint32_t baud_rate = logger::global_logger->get_baud_rate();
    logger::global_logger->set_baud_rate(115200);
    ::testing::internal::CaptureStdout();
    EXPECT_FALSE(device.find_late_address_());
    std::string log = ::testing::internal::GetCapturedStdout();
    logger::global_logger->set_baud_rate(baud_rate);
    return log;
  }
  ListBus bus_;
};

TEST_F(FindLateAddress, TakesTheDeviceAtItsIndex) {
  this->boot_({rom(1)});
  LateDevice device(this->bus_);
  device.set_index(1);
  EXPECT_FALSE(device.check_address_or_index_());
  this->bus_.answers = {rom(1), rom(2)};
  EXPECT_TRUE(device.find_late_address_());
  EXPECT_EQ(device.address(), rom(2));
}

TEST_F(FindLateAddress, TakesNoneOfSeveralWithoutAnIndex) {
  this->boot_({});
  LateDevice device(this->bus_);
  EXPECT_FALSE(device.check_address_or_index_());
  this->bus_.answers = {rom(1), rom(2)};
  EXPECT_NE(this->log_of_failure_(device).find("More than one device"), std::string::npos);
  EXPECT_EQ(this->log_of_failure_(device), "");  // Not again on every update
  EXPECT_EQ(device.address(), 0u);
}

TEST_F(FindLateAddress, UsesTheSearchOfAnotherDevice) {
  this->boot_({});
  LateDevice first(this->bus_), second(this->bus_);
  first.set_index(0);
  EXPECT_FALSE(first.check_address_or_index_());
  EXPECT_FALSE(second.check_address_or_index_());
  this->bus_.answers = {rom(1)};
  EXPECT_TRUE(first.find_late_address_());
  EXPECT_TRUE(second.find_late_address_());
  EXPECT_EQ(second.address(), rom(1));
}

}  // namespace esphome::one_wire::testing
