#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>

#include "esphome/components/wifi/expected_disconnect.h"

namespace esphome::wifi::testing {
namespace {

constexpr uint8_t OLD_AP[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
constexpr uint8_t NEW_AP[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x02};
constexpr uint8_t NO_AP[6] = {};

ExpectedDisconnect armed() {
  ExpectedDisconnect expected;
  expected.arm(OLD_AP);
  return expected;
}

TEST(ExpectedDisconnectTest, PreviousApLeaveIsExpectedOnce) {
  auto expected = armed();

  EXPECT_EQ(expected.consume_disconnect(OLD_AP, true), ExpectedLeave::EXPECTED_LEAVE_AP);
  EXPECT_FALSE(expected.is_previous_ap(OLD_AP));
  // A second leave from the same AP is a real disconnect
  EXPECT_EQ(expected.consume_disconnect(OLD_AP, true), ExpectedLeave::EXPECTED_LEAVE_NONE);
}

TEST(ExpectedDisconnectTest, OtherDisconnectsAreRealAndEndTheExpectation) {
  auto other_ap = armed();
  EXPECT_EQ(other_ap.consume_disconnect(NEW_AP, true), ExpectedLeave::EXPECTED_LEAVE_NONE);
  EXPECT_EQ(other_ap.consume_disconnect(OLD_AP, true), ExpectedLeave::EXPECTED_LEAVE_NONE);

  auto other_reason = armed();
  EXPECT_EQ(other_reason.consume_disconnect(OLD_AP, false), ExpectedLeave::EXPECTED_LEAVE_NONE);
  EXPECT_EQ(other_reason.consume_disconnect(OLD_AP, true), ExpectedLeave::EXPECTED_LEAVE_NONE);
}

TEST(ExpectedDisconnectTest, QueuedConnectionFromPreviousApKeepsTheExpectation) {
  auto expected = armed();

  EXPECT_TRUE(expected.is_previous_ap(OLD_AP));
  EXPECT_FALSE(expected.is_previous_ap(NEW_AP));
  EXPECT_EQ(expected.consume_disconnect(OLD_AP, true), ExpectedLeave::EXPECTED_LEAVE_AP);
}

TEST(ExpectedDisconnectTest, NothingIsExpectedUnlessArmed) {
  ExpectedDisconnect expected;
  EXPECT_FALSE(expected.is_previous_ap(OLD_AP));
  EXPECT_EQ(expected.consume_disconnect(OLD_AP, true), ExpectedLeave::EXPECTED_LEAVE_NONE);

  auto cleared = armed();
  cleared.clear();
  EXPECT_EQ(cleared.consume_disconnect(OLD_AP, true), ExpectedLeave::EXPECTED_LEAVE_NONE);
}

// Stands in for esp_wifi_sta_get_ap_info() and esp_wifi_disconnect(): the AP record is gone after disconnecting
struct Driver {
  bool has_ap{true};
  bool disconnect_ok{true};
  const uint8_t *ap{OLD_AP};

  bool read_bssid(uint8_t *out) const {
    if (!this->has_ap)
      return false;
    std::copy_n(this->ap, 6, out);
    return true;
  }
  bool disconnect() {
    this->has_ap = false;
    return this->disconnect_ok;
  }
};

bool disconnect(ExpectedDisconnect &expected, Driver &driver) {
  return expected.disconnect_and_expect_leave([&driver](uint8_t *out) { return driver.read_bssid(out); },
                                              [&driver]() { return driver.disconnect(); });
}

TEST(ExpectedDisconnectTest, DisconnectExpectsTheLeaveOfTheApItLeft) {
  ExpectedDisconnect expected;
  Driver driver;

  EXPECT_TRUE(disconnect(expected, driver));
  EXPECT_EQ(expected.consume_disconnect(OLD_AP, true), ExpectedLeave::EXPECTED_LEAVE_AP);
}

TEST(ExpectedDisconnectTest, FailedDisconnectExpectsNothing) {
  auto expected = armed();
  Driver driver;
  driver.ap = NEW_AP;
  driver.disconnect_ok = false;

  EXPECT_FALSE(disconnect(expected, driver));
  // The earlier expectation is dropped too
  EXPECT_FALSE(expected.is_previous_ap(OLD_AP));
  EXPECT_FALSE(expected.is_previous_ap(NEW_AP));
}

TEST(ExpectedDisconnectTest, DisconnectWithoutApExpectsTheAttemptsLeave) {
  ExpectedDisconnect expected;
  Driver driver;
  driver.has_ap = false;

  EXPECT_TRUE(disconnect(expected, driver));
  // A real AP never matches the attempt's zero BSSID
  EXPECT_FALSE(expected.is_previous_ap(NEW_AP));
  // The driver reports the attempt as left, with no BSSID, after the next one starts
  EXPECT_EQ(expected.consume_disconnect(NO_AP, true), ExpectedLeave::EXPECTED_LEAVE_ATTEMPT);
  EXPECT_EQ(expected.consume_disconnect(NO_AP, true), ExpectedLeave::EXPECTED_LEAVE_NONE);
}

TEST(ExpectedDisconnectTest, AttemptLeaveMayCarryTheApItHadPicked) {
  ExpectedDisconnect expected;
  Driver driver;
  driver.has_ap = false;

  EXPECT_TRUE(disconnect(expected, driver));
  // Torn down while authenticating: the leave names that AP, but a queued connection from it is not kept
  EXPECT_FALSE(expected.is_previous_ap(OLD_AP));
  EXPECT_EQ(expected.consume_disconnect(OLD_AP, true), ExpectedLeave::EXPECTED_LEAVE_ATTEMPT);
  EXPECT_EQ(expected.consume_disconnect(OLD_AP, true), ExpectedLeave::EXPECTED_LEAVE_NONE);
}

TEST(ExpectedDisconnectTest, AttemptLeaveExpectationEndsOnARealFailure) {
  ExpectedDisconnect expected;
  Driver driver;
  driver.has_ap = false;

  EXPECT_TRUE(disconnect(expected, driver));
  // A probe failure of the new attempt is real, and nothing stays expected after it
  EXPECT_EQ(expected.consume_disconnect(NO_AP, false), ExpectedLeave::EXPECTED_LEAVE_NONE);
  EXPECT_EQ(expected.consume_disconnect(NO_AP, true), ExpectedLeave::EXPECTED_LEAVE_NONE);
}

}  // namespace
}  // namespace esphome::wifi::testing
