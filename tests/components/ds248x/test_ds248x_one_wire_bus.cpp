#include <algorithm>
#include <iterator>
#include <vector>

#include "common.h"
#include "esphome/core/helpers.h"

namespace esphome::ds248x::testing {

static constexpr uint8_t READ_POINTER_TO_DATA[] = {DS248X_COMMAND_SETREADPTR, DS248X_POINTER_DATA};

class DS248xOneWireBusTest : public DS248xTest {
 protected:
  void SetUp() override {
    DS248xTest::SetUp();
    this->wire_.set_parent(&this->hub_);
    this->wire_.set_channel(4);
  }

  DS248xOneWireBus wire_;
};

TEST_F(DS248xOneWireBusTest, FailedHubFailsBusSetupWithoutTraffic) {
  this->bus_.nack_all = true;
  this->hub_.setup();
  ASSERT_TRUE(this->hub_.is_failed());
  this->bus_.nack_all = false;

  const unsigned transfers = this->bus_.transfers;
  this->wire_.setup();
  EXPECT_TRUE(this->wire_.is_failed());
  EXPECT_TRUE(this->wire_.status_has_error());
  EXPECT_EQ(this->wire_.reset_int(), 0);
  EXPECT_EQ(this->bus_.transfers, transfers);
}

TEST_F(DS248xOneWireBusTest, ResetReportsNoPresenceWhileRecoveryPending) {
  this->setup_hub();
  this->fail_recovery();
  AppSetupState::set_complete(true);
  EXPECT_EQ(this->wire_.reset_int(), 0);
}

TEST_F(DS248xOneWireBusTest, ResetReportsBusErrorOnPlainI2CFailure) {
  this->setup_hub();
  this->bus_.nack_command = DS248X_COMMAND_CHANNELSELECT;
  EXPECT_EQ(this->wire_.reset_int(), -1);
  EXPECT_FALSE(this->hub_.is_recovery_pending());
}

TEST_F(DS248xOneWireBusTest, ResetReportsPresenceStateOnHealthyHub) {
  this->setup_hub();
  EXPECT_EQ(this->wire_.reset_int(), 0);
  EXPECT_EQ(this->bus_.channel, 4);
}

TEST_F(DS248xOneWireBusTest, ResetReportsNoPresenceWhenResetStartsFailedRecovery) {
  this->setup_hub();
  this->bus_.stick_busy = true;
  this->bus_.nack_command = DS248X_COMMAND_RESET;
  EXPECT_EQ(this->wire_.reset_int(), 0);
  EXPECT_TRUE(this->hub_.is_recovery_pending());
}

TEST_F(DS248xOneWireBusTest, ReadsReturnWireBytesOnHealthyHub) {
  static constexpr uint8_t BYTES[8] = {0x28, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07};
  this->setup_hub();
  std::copy(std::begin(BYTES), std::end(BYTES), this->bus_.wire_bytes);
  EXPECT_EQ(this->wire_.read8(), 0x28);
  this->bus_.byte_reads = 0;
  EXPECT_EQ(this->wire_.read64(), 0x0706050403020128ULL);
}

TEST_F(DS248xOneWireBusTest, ReadsReturnAllOnesWithoutTrafficOnFailedHub) {
  this->bus_.nack_all = true;
  this->hub_.setup();
  ASSERT_TRUE(this->hub_.is_failed());
  this->bus_.nack_all = false;

  const unsigned transfers = this->bus_.transfers;
  EXPECT_EQ(this->wire_.read8(), 0xFF);
  EXPECT_EQ(this->wire_.read64(), UINT64_MAX);
  EXPECT_EQ(this->bus_.transfers, transfers);
}

TEST_F(DS248xOneWireBusTest, ReadsReturnAllOnesWithoutTrafficDuringBackoff) {
  this->setup_hub();
  this->fail_recovery();
  AppSetupState::set_complete(true);

  const unsigned transfers = this->bus_.transfers;
  EXPECT_EQ(this->wire_.read8(), 0xFF);
  EXPECT_EQ(this->wire_.read64(), UINT64_MAX);
  EXPECT_EQ(this->bus_.transfers, transfers);
}

TEST_F(DS248xOneWireBusTest, Read8ReturnsIdleByteOnI2CFailure) {
  this->setup_hub();
  this->bus_.nack_byte_read = 0;
  uint8_t value = 0;
  EXPECT_FALSE(this->wire_.read8_checked(value));
  EXPECT_EQ(this->wire_.read8(), 0xFF);
}

TEST_F(DS248xOneWireBusTest, Read64ReturnsAllOnesWhenALaterByteFails) {
  this->setup_hub();
  this->bus_.nack_byte_read = 3;
  EXPECT_EQ(this->wire_.read64(), UINT64_MAX);
  EXPECT_EQ(this->bus_.byte_reads, 3);
}

// A search takes 64 of them per device. The command moves the read pointer to the status register itself.
TEST_F(DS248xTest, TripletTakesOneWriteAndOneRead) {
  this->setup_hub();
  EXPECT_EQ(this->bus_.write_readv(ADDRESS, READ_POINTER_TO_DATA, sizeof(READ_POINTER_TO_DATA), nullptr, 0),
            i2c::ERROR_OK);
  this->bus_.transfers = 0;
  uint8_t status = 0;
  EXPECT_TRUE(this->hub_.search_triplet(false, status));
  EXPECT_EQ(status, DS248X_STATUS_SBR | DS248X_STATUS_TSB | DS248X_STATUS_DIR);
  EXPECT_EQ(this->bus_.transfers, 2u);
}

TEST_F(DS248xTest, TripletReturnsTheStatusAfterTheBusyBitClears) {
  this->setup_hub();
  this->bus_.busy_reads = 2;
  uint8_t status = 0;
  EXPECT_TRUE(this->hub_.search_triplet(false, status));
  EXPECT_EQ(status, DS248X_STATUS_SBR | DS248X_STATUS_TSB | DS248X_STATUS_DIR);
}

// The addresses differ in several bits, so the search has to branch in both directions
TEST_F(DS248xOneWireBusTest, SearchFindsAllDevicesWhileTheChipIsBusy) {
  std::vector<uint64_t> expected;
  for (const uint8_t serial : {0x00, 0x01, 0x02, 0x83, 0xFF}) {
    const uint8_t rom[7] = {0x28, serial, static_cast<uint8_t>(serial ^ 0x5A)};
    uint64_t address = uint64_t{crc8(rom, 7)} << 56;
    for (int i = 0; i < 7; i++)
      address |= uint64_t{rom[i]} << (i * 8);
    expected.push_back(address);
  }
  this->bus_.devices = expected;
  this->bus_.busy_reads = 1;
  this->setup_hub();
  this->wire_.search();
  std::vector<uint64_t> found = this->wire_.get_devices();
  std::sort(found.begin(), found.end());
  std::sort(expected.begin(), expected.end());
  EXPECT_EQ(found, expected);
}

TEST_F(DS248xOneWireBusTest, StrongPullupSetsAndClearsSpuBit) {
  this->setup_hub();
  EXPECT_TRUE(this->wire_.supports_strong_pullup());
  EXPECT_TRUE(this->wire_.enable_strong_pullup(true));
  EXPECT_EQ(this->bus_.config() & DS248X_CONFIG_STRONG_PULLUP, DS248X_CONFIG_STRONG_PULLUP);
  EXPECT_TRUE(this->wire_.enable_strong_pullup(false));
  EXPECT_EQ(this->bus_.config() & DS248X_CONFIG_STRONG_PULLUP, 0);
}

TEST_F(DS248xOneWireBusTest, StrongPullupKeepsActivePullupSetting) {
  this->hub_.set_active_pullup(true);
  this->setup_hub();
  ASSERT_TRUE(this->wire_.enable_strong_pullup(true));
  EXPECT_EQ(this->bus_.config(), DS248X_CONFIG_ACTIVE_PULLUP | DS248X_CONFIG_STRONG_PULLUP);
  ASSERT_TRUE(this->wire_.enable_strong_pullup(false));
  EXPECT_EQ(this->bus_.config(), DS248X_CONFIG_ACTIVE_PULLUP);
}

TEST_F(DS248xOneWireBusTest, StrongPullupOffDetectsResetAndRecoversChannel) {
  this->hub_.set_active_pullup(true);
  this->setup_hub();
  ASSERT_EQ(this->wire_.reset_int(), 0);
  ASSERT_EQ(this->bus_.channel, 4);
  ASSERT_TRUE(this->wire_.enable_strong_pullup(true));

  // The chip resets during the conversion: RST is set and the channel is back at 0.
  this->bus_.power_on_reset();
  EXPECT_FALSE(this->wire_.enable_strong_pullup(false));
  EXPECT_FALSE(this->hub_.is_recovery_pending());
  EXPECT_EQ(this->bus_.config(), DS248X_CONFIG_ACTIVE_PULLUP);
  EXPECT_EQ(this->wire_.reset_int(), 0);
  EXPECT_EQ(this->bus_.channel, 4);

  // The recovered chip still accepts the strong pull-up afterwards.
  EXPECT_TRUE(this->wire_.enable_strong_pullup(true));
  EXPECT_EQ(this->bus_.config(), DS248X_CONFIG_ACTIVE_PULLUP | DS248X_CONFIG_STRONG_PULLUP);
  EXPECT_TRUE(this->wire_.enable_strong_pullup(false));
}

TEST_F(DS248xOneWireBusTest, ReservationIsSharedByAllChannelsOfTheHub) {
  this->setup_hub();
  DS248xOneWireBus other_channel;
  other_channel.set_parent(&this->hub_);
  other_channel.set_channel(0);

  EXPECT_FALSE(this->wire_.is_reserved());
  EXPECT_FALSE(other_channel.is_reserved());

  ASSERT_TRUE(this->wire_.try_reserve());
  EXPECT_TRUE(this->wire_.is_reserved());
  EXPECT_TRUE(other_channel.is_reserved());
  EXPECT_FALSE(other_channel.try_reserve());

  // Releasing through another channel frees the whole chip
  other_channel.release_reservation();
  EXPECT_FALSE(this->wire_.is_reserved());
  EXPECT_FALSE(other_channel.is_reserved());
  ASSERT_TRUE(other_channel.try_reserve());
  EXPECT_FALSE(this->wire_.try_reserve());
  other_channel.release_reservation();
}

TEST_F(DS248xOneWireBusTest, FailedHubHasNoStrongPullup) {
  this->bus_.nack_all = true;
  this->hub_.setup();
  ASSERT_TRUE(this->hub_.is_failed());
  this->bus_.nack_all = false;

  const unsigned transfers = this->bus_.transfers;
  EXPECT_FALSE(this->wire_.supports_strong_pullup());
  EXPECT_FALSE(this->wire_.enable_strong_pullup(true));
  EXPECT_EQ(this->bus_.transfers, transfers);
}

}  // namespace esphome::ds248x::testing
