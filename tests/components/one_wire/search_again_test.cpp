// OneWireBus::search_again(): what a later search may change in the device list.
// OneWireDevice::find_late_address_(): which device a sensor takes from it.

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "esphome/components/logger/logger.h"
#include "esphome/components/one_wire/one_wire.h"
#include "esphome/components/one_wire/one_wire_bus.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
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

  size_t searched{0};  ///< Calls of search_int()

  ~ListBus() { App.scheduler.cancel_timeout(this); }
  size_t capacity() const { return this->devices_.capacity(); }
  /// Run the main loop until the search is over
  void finish_search() {
    for (size_t loop = 0; this->is_searching() && loop < 100; loop++)
      App.scheduler.call(millis());
    EXPECT_FALSE(this->is_searching());
  }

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
    this->searched++;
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
    this->bus_.expect_devices(4);
  }
  void search_again_(const Devices &found, uint32_t now = 100000) {
    this->bus_.answers = found;
    this->bus_.search_again(now);
    this->bus_.finish_search();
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

TEST_F(SearchAgain, DropsTheResultWhenTheBusFailsInTheSecondPass) {
  this->boot_({rom(1)});
  this->bus_.resets_until_failure = 4;  // The first pass takes three
  this->search_again_({rom(1), rom(2)});
  EXPECT_EQ(this->bus_.get_devices(), (Devices{rom(1)}));
}

// The first search leaves the count of its first pass behind, the second one fails at the same count
TEST_F(SearchAgain, DropsTheResultWhenTheBusFailsAtTheCountOfAnEarlierSearch) {
  this->boot_({});
  this->bus_.resets_until_failure = 3;
  this->search_again_({rom(1), rom(2)});
  this->bus_.resets_until_failure = 2;
  this->search_again_({rom(1), rom(2)}, 200000);
  EXPECT_TRUE(this->bus_.get_devices().empty());
}

TEST_F(SearchAgain, DropsADeviceThatAnswersOnlyInTheFirstPass) {
  this->boot_({rom(1)});
  this->bus_.answers = {rom(1), rom(2)};
  this->bus_.search_again(100000);
  for (size_t loop = 0; loop < 3; loop++)
    App.scheduler.call(millis());
  EXPECT_EQ(this->bus_.get_devices().size(), 2u);
  this->bus_.answers = {rom(1)};
  this->bus_.finish_search();
  EXPECT_EQ(this->bus_.get_devices(), (Devices{rom(1)}));
}

// A bus reports a lost bit like the end of the search. A sensor without an index would take rom(1) as the only one.
TEST_F(SearchAgain, DropsTheResultWhenASearchEndsEarly) {
  this->boot_({});
  this->bus_.aborts_after = 1;
  this->search_again_({rom(1), rom(2)});
  EXPECT_TRUE(this->bus_.get_devices().empty());
}

// A bad device behind the expected ones must not hide them
TEST_F(SearchAgain, StopsBehindTheLastExpectedDevice) {
  this->bus_.expect_devices(1);
  this->search_again_({rom(1), rom(2) ^ 0x100});
  EXPECT_EQ(this->bus_.get_devices(), (Devices{rom(1)}));
}

TEST_F(SearchAgain, DoesNotSearchWhenNoDeviceIsExpected) {
  this->search_again_({rom(1)});
  EXPECT_EQ(this->bus_.searched, 0u);
}

TEST_F(SearchAgain, KeepsTheLargestExpectedCount) {
  this->boot_({});
  this->bus_.expect_devices(2);
  this->search_again_({rom(1), rom(2), rom(3)});
  EXPECT_EQ(this->bus_.get_devices().size(), 3u);
}

TEST_F(SearchAgain, AFullSearchReplacesTheRunningOne) {
  this->boot_({rom(1), rom(2)});
  this->bus_.search_again(100000);
  this->bus_.answers = {};
  this->bus_.search();
  ASSERT_FALSE(this->bus_.is_searching());
  App.scheduler.call(millis());
  EXPECT_TRUE(this->bus_.get_devices().empty());
}

TEST_F(SearchAgain, NeverGrowsTheReservedMemory) {
  this->boot_({});
  const size_t capacity = this->bus_.capacity();
  EXPECT_EQ(capacity, 4u);
  this->search_again_({rom(1), rom(2), rom(3), rom(4), rom(5), rom(6)});
  EXPECT_EQ(this->bus_.capacity(), capacity);
  EXPECT_EQ(this->bus_.get_devices().size(), capacity);
}

TEST_F(SearchAgain, ReadsOneDevicePerLoop) {
  this->boot_({});
  this->bus_.searched = 0;
  this->bus_.answers = {rom(1), rom(2), rom(3)};
  this->bus_.search_again(100000);
  EXPECT_EQ(this->bus_.searched, 0u);
  // Two passes, each reads the three devices and the end of the search
  for (size_t loop = 1; loop <= 8; loop++) {
    EXPECT_TRUE(this->bus_.is_searching());
    App.scheduler.call(millis());
    EXPECT_EQ(this->bus_.searched, loop);
  }
  EXPECT_FALSE(this->bus_.is_searching());
  EXPECT_EQ(this->bus_.get_devices().size(), 3u);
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
  // The first call starts the search, a call after it takes the address
  void start_search_(LateDevice &device) {
    EXPECT_FALSE(device.find_late_address_());
    this->bus_.finish_search();
  }
  ListBus bus_;
};

TEST_F(FindLateAddress, TakesTheDeviceAtItsIndex) {
  this->boot_({rom(1)});
  LateDevice device(this->bus_);
  device.set_index(1);
  EXPECT_FALSE(device.check_address_or_index_(true));
  this->bus_.answers = {rom(1), rom(2)};
  this->start_search_(device);
  EXPECT_TRUE(device.find_late_address_());
  EXPECT_EQ(device.address(), rom(2));
}

TEST_F(FindLateAddress, TakesNoneOfSeveralWithoutAnIndex) {
  this->boot_({});
  LateDevice device(this->bus_);
  EXPECT_FALSE(device.check_address_or_index_(true));
  this->bus_.answers = {rom(1), rom(2)};
  this->start_search_(device);
  EXPECT_NE(this->log_of_failure_(device).find("More than one device"), std::string::npos);
  EXPECT_EQ(this->log_of_failure_(device), "");  // Not again on every update
  EXPECT_EQ(device.address(), 0u);
}

// Halfway through the search, the first of two devices looks like the only one
TEST_F(FindLateAddress, WaitsForTheEndOfTheSearch) {
  this->boot_({});
  LateDevice device(this->bus_);
  EXPECT_FALSE(device.check_address_or_index_(true));
  this->bus_.answers = {rom(1), rom(2)};
  EXPECT_FALSE(device.find_late_address_());
  while (this->bus_.is_searching()) {
    EXPECT_FALSE(device.find_late_address_());
    App.scheduler.call(millis());
  }
  EXPECT_EQ(device.address(), 0u);
}

// A device that stays missing starts one search after the other, and must not keep the others waiting
TEST_F(FindLateAddress, TakesAConfirmedDeviceDuringTheNextSearch) {
  this->boot_({});
  LateDevice device(this->bus_);
  device.set_index(0);
  EXPECT_FALSE(device.check_address_or_index_(true));
  this->bus_.expect_devices(2);
  this->bus_.answers = {rom(1)};
  this->start_search_(device);
  this->bus_.search_again(100000);
  EXPECT_TRUE(this->bus_.is_searching());
  EXPECT_TRUE(device.find_late_address_());
  EXPECT_EQ(device.address(), rom(1));
}

TEST_F(FindLateAddress, UsesTheSearchOfAnotherDevice) {
  this->boot_({});
  LateDevice first(this->bus_), second(this->bus_);
  first.set_index(0);
  EXPECT_FALSE(first.check_address_or_index_(true));
  EXPECT_FALSE(second.check_address_or_index_(true));
  this->bus_.answers = {rom(1)};
  this->start_search_(first);
  EXPECT_TRUE(first.find_late_address_());
  EXPECT_TRUE(second.find_late_address_());
  EXPECT_EQ(second.address(), rom(1));
}

TEST_F(FindLateAddress, ReportsSeveralFoundByTheSearchOfAnotherDevice) {
  this->boot_({});
  LateDevice first(this->bus_), second(this->bus_);
  first.set_index(0);
  EXPECT_FALSE(first.check_address_or_index_(true));
  EXPECT_FALSE(second.check_address_or_index_(true));
  this->bus_.answers = {rom(1), rom(2)};
  this->start_search_(first);
  EXPECT_TRUE(first.find_late_address_());
  EXPECT_NE(this->log_of_failure_(second).find("More than one device"), std::string::npos);
  EXPECT_EQ(this->log_of_failure_(second), "");
}

TEST_F(FindLateAddress, KeepsAnAddressThatIsSet) {
  this->boot_({rom(1)});
  LateDevice device(this->bus_);
  device.set_address(rom(2));
  EXPECT_TRUE(device.find_late_address_());
  EXPECT_EQ(device.address(), rom(2));
}

TEST_F(SearchAgain, DoesNotStartWhileReserved) {
  this->boot_({rom(1)});
  ASSERT_TRUE(this->bus_.try_reserve());
  this->bus_.answers = {rom(1), rom(2)};
  const size_t searched_before = this->bus_.searched;
  this->bus_.search_again(100000);
  EXPECT_FALSE(this->bus_.is_searching());
  EXPECT_EQ(this->bus_.searched, searched_before);  // only the boot search

  this->bus_.release_reservation();
  this->bus_.search_again(100000);
  EXPECT_TRUE(this->bus_.is_searching());
  for (int i = 0; i < 10 && this->bus_.is_searching(); i++) {
    delay(60);
    App.scheduler.call(millis());
  }
  EXPECT_FALSE(this->bus_.is_searching());
  EXPECT_EQ(this->bus_.get_devices(), (Devices{rom(1), rom(2)}));
}

TEST_F(SearchAgain, StepsWaitWhileReservedAndResumeAfterRelease) {
  this->boot_({rom(1)});
  this->bus_.answers = {rom(1), rom(2)};
  this->bus_.search_again(100000);
  ASSERT_TRUE(this->bus_.is_searching());
  ASSERT_TRUE(this->bus_.try_reserve());

  const size_t searched_before = this->bus_.searched;
  App.scheduler.call(millis());  // the scheduled step runs into the reservation
  EXPECT_EQ(this->bus_.searched, searched_before);
  EXPECT_TRUE(this->bus_.is_searching());

  this->bus_.release_reservation();
  for (int i = 0; i < 20 && this->bus_.is_searching(); i++) {
    delay(60);
    App.scheduler.call(millis());
  }
  EXPECT_FALSE(this->bus_.is_searching());
  EXPECT_EQ(this->bus_.get_devices(), (Devices{rom(1), rom(2)}));
}

TEST_F(FindLateAddress, ReservesNothingForADriverWithoutLateSearch) {
  this->boot_({});
  LateDevice device(this->bus_);
  EXPECT_FALSE(device.check_address_or_index_());
  device.set_index(254);
  EXPECT_FALSE(device.check_address_or_index_());
  EXPECT_EQ(this->bus_.capacity(), 0u);
}

}  // namespace esphome::one_wire::testing
