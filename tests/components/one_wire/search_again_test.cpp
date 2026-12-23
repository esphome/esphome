// OneWireBus::search_again(): what a later search may change in the device list.

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "esphome/components/one_wire/one_wire_bus.h"
#include "esphome/core/application.h"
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
  bool search_again_(const Devices &found) {
    this->bus_.answers = found;
    LoopBlockingGuard guard{nullptr, nullptr, 100000};
    return this->bus_.search_again();
  }
  ListBus bus_;
};

TEST_F(SearchAgain, AddsDevicesBehindTheKnownOnes) {
  this->boot_({rom(1)});
  EXPECT_TRUE(this->search_again_({rom(1), rom(2), rom(3)}));
  EXPECT_EQ(this->bus_.get_devices(), (Devices{rom(1), rom(2), rom(3)}));
}

TEST_F(SearchAgain, KeepsTheListWhenADeviceSortsBeforeAKnownOne) {
  this->boot_({rom(1), rom(3)});
  EXPECT_TRUE(this->search_again_({rom(1), rom(2), rom(3)}));
  EXPECT_EQ(this->bus_.get_devices(), (Devices{rom(1), rom(3)}));
}

TEST_F(SearchAgain, KeepsTheListWhenAKnownDeviceIsMissing) {
  this->boot_({rom(1), rom(2)});
  EXPECT_TRUE(this->search_again_({rom(2), rom(3)}));
  EXPECT_EQ(this->bus_.get_devices(), (Devices{rom(1), rom(2)}));
}

TEST_F(SearchAgain, KeepsTheListWhenNothingAnswers) {
  this->boot_({rom(1), rom(2)});
  EXPECT_TRUE(this->search_again_({}));
  EXPECT_EQ(this->bus_.get_devices(), (Devices{rom(1), rom(2)}));
}

// The bad address may be a real device, and the ones behind it would get the wrong index
TEST_F(SearchAgain, DropsTheResultAfterABadChecksum) {
  this->boot_({rom(1)});
  EXPECT_TRUE(this->search_again_({rom(1), rom(2), rom(3) ^ 0x100, rom(4)}));
  EXPECT_EQ(this->bus_.get_devices(), (Devices{rom(1)}));
}

TEST_F(SearchAgain, DropsTheResultWhenTheBusFailsMidway) {
  this->boot_({rom(1)});
  this->bus_.resets_until_failure = 2;
  EXPECT_TRUE(this->search_again_({rom(1), rom(2), rom(3)}));
  EXPECT_EQ(this->bus_.get_devices(), (Devices{rom(1)}));
}

// A bus reports a lost bit like the end of the search. A sensor without an index would take rom(1) as the only one.
TEST_F(SearchAgain, DropsTheResultWhenASearchEndsEarly) {
  this->boot_({});
  this->bus_.aborts_after = 1;
  EXPECT_TRUE(this->search_again_({rom(1), rom(2)}));
  EXPECT_TRUE(this->bus_.get_devices().empty());
}

TEST_F(SearchAgain, NeverGrowsTheReservedMemory) {
  this->boot_({});
  const size_t capacity = this->bus_.capacity();
  EXPECT_TRUE(this->search_again_({rom(1), rom(2), rom(3), rom(4), rom(5), rom(6)}));
  EXPECT_EQ(this->bus_.capacity(), capacity);
  EXPECT_EQ(this->bus_.get_devices().size(), capacity);
}

TEST_F(SearchAgain, RunsOncePerInterval) {
  this->boot_({});
  EXPECT_TRUE(this->search_again_({}));
  EXPECT_FALSE(this->search_again_({rom(1)}));
  EXPECT_TRUE(this->bus_.get_devices().empty());
}

}  // namespace esphome::one_wire::testing
