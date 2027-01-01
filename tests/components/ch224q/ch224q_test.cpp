#include <gtest/gtest.h>

#include <array>

#include "esphome/components/ch224q/ch224q.h"

namespace esphome::ch224q::testing {

using Caps = std::array<uint8_t, SOURCE_CAPS_SIZE>;

// Read from a CH224Q on a 45 W charger: 5, 9, 12 and 15 V at 3 A, 20 V at 2.25 A and two PPS ranges
static constexpr Caps CHARGER_45W = {0xA1, 0x71, 0x2C, 0x91, 0x01, 0x08, 0x2C, 0xD1, 0x02, 0x00,
                                     0x2C, 0xC1, 0x03, 0x00, 0x2C, 0xB1, 0x04, 0x00, 0xE1, 0x40,
                                     0x06, 0x00, 0x3C, 0x21, 0xDC, 0xC0, 0x38, 0x21, 0x40, 0xC1};
// Read from a CH224Q on a 20 W charger: 5 V at 3 A, 9 V at 2.22 A, 12 V at 1.67 A and two PPS ranges
static constexpr Caps CHARGER_20W = {0xA1, 0x51, 0x2C, 0x91, 0x01, 0x08, 0xDE, 0xD0, 0x02, 0x00, 0xA7,
                                     0xC0, 0x03, 0x00, 0x3C, 0x21, 0x76, 0xC0, 0x28, 0x21, 0xDC, 0xC0};
static constexpr Caps NO_CAPS = {};

static std::string format(const Caps &caps) {
  char buf[CAPABILITIES_TEXT_SIZE];
  const size_t len = format_source_caps(caps, buf, sizeof(buf));
  return {buf, len};
}

// The same charger with only its first `count` objects
static Caps truncated(uint8_t count) {
  Caps caps = CHARGER_45W;
  caps[1] = (caps[1] & 0x8F) | (count << 4);
  return caps;
}

TEST(CH224QSourceCaps, Count) {
  EXPECT_EQ(source_caps_count(CHARGER_45W), 7);
  EXPECT_EQ(source_caps_count(truncated(2)), 2);
  EXPECT_EQ(source_caps_count(NO_CAPS), 0);
}

TEST(CH224QSourceCaps, OtherMessagesAreIgnored) {
  Caps extended = CHARGER_45W;
  extended[1] |= 0x80;
  EXPECT_EQ(source_caps_count(extended), 0);
  Caps request = CHARGER_45W;
  request[0] = (request[0] & 0xE0) | 0x02;
  EXPECT_EQ(source_caps_count(request), 0);
}

TEST(CH224QSourceCaps, Format) {
  EXPECT_EQ(format(CHARGER_45W), "5.0V 3.00A, 9.0V 3.00A, 12.0V 3.00A, 15.0V 3.00A, 20.0V 2.25A, "
                                 "3.3-11.0V 3.00A PPS, 3.3-16.0V 2.80A PPS");
  EXPECT_EQ(format(truncated(1)), "5.0V 3.00A");
  EXPECT_EQ(format(NO_CAPS), "");
}

TEST(CH224QSourceCaps, LongestTextFits) {
  // Seven PPS objects of 10.0-20.0 V at 5 A
  Caps caps = CHARGER_45W;
  for (size_t i = 2; i < caps.size(); i += 4) {
    caps[i] = 0x64;
    caps[i + 1] = 0x64;
    caps[i + 2] = 0x90;
    caps[i + 3] = 0xC1;
  }
  const std::string text = format(caps);
  EXPECT_EQ(text.size(), 7 * 20 + 6 * 2);
  EXPECT_TRUE(text.ends_with(", 10.0-20.0V 5.00A PPS"));
}

TEST(CH224QContractVoltage, FollowsTheRequestWhenOffered) {
  static constexpr uint8_t EXPECTED[] = {5, 9, 12, 15, 20};
  for (uint8_t request = 0; request < sizeof(EXPECTED); request++)
    EXPECT_EQ(contract_voltage(STATUS_PD, request, CHARGER_45W), EXPECTED[request]);
}

TEST(CH224QContractVoltage, NextLowerWhenNotOffered) {
  // Measured on VBUS: the chip settles at 12 V for both
  EXPECT_EQ(contract_voltage(STATUS_PD, 3, CHARGER_20W), 12);
  EXPECT_EQ(contract_voltage(STATUS_PD, 4, CHARGER_20W), 12);
  EXPECT_EQ(contract_voltage(STATUS_PD, 2, truncated(2)), 9);
  EXPECT_EQ(contract_voltage(STATUS_PD, 5, CHARGER_45W), 20);
}

TEST(CH224QContractVoltage, UnknownWithoutCapabilities) { EXPECT_EQ(contract_voltage(STATUS_PD, 4, NO_CAPS), 0); }

TEST(CH224QContractVoltage, UnknownInPpsAndAvsModes) {
  EXPECT_EQ(contract_voltage(STATUS_PD, 6, CHARGER_45W), 0);
  EXPECT_EQ(contract_voltage(STATUS_PD, 7, CHARGER_45W), 0);
}

TEST(CH224QContractVoltage, WithoutPd) {
  EXPECT_EQ(contract_voltage(0, 4, NO_CAPS), 5);
  EXPECT_EQ(contract_voltage(STATUS_BC12, 4, NO_CAPS), 5);
  EXPECT_EQ(contract_voltage(STATUS_BC12 | STATUS_QC2, 4, NO_CAPS), 0);
}

TEST(CH224QContractVoltage, ExtendedPowerRange) { EXPECT_EQ(contract_voltage(STATUS_PD | STATUS_EPR, 5, NO_CAPS), 28); }

}  // namespace esphome::ch224q::testing
