#include "esphome/components/ruuvi_ble/ruuvi_ble.h"

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

namespace esphome::ruuvi_ble::testing {

// Least significant byte first, as from_scan_result() takes them
static constexpr uint8_t MAC[6] = {0xE8, 0x7D, 0x2F, 0xD3, 0x56, 0xFF};

// Wraps a manufacturer data record (company ID little-endian, then payload) in an advertisement
static ble_device_base::ESPBTDevice device_from(const std::vector<uint8_t> &record) {
  std::vector<uint8_t> adv = {static_cast<uint8_t>(record.size() + 1), 0xFF};
  adv.insert(adv.end(), record.begin(), record.end());
  ble_device_base::ESPBTDevice device;
  device.from_scan_result(MAC, -60, 0, adv.data(), static_cast<uint16_t>(adv.size()));
  return device;
}

// Valid RAWv2 frame from the Ruuvi data format 5 specification
static const std::vector<uint8_t> RAWV2 = {0x99, 0x04, 0x05, 0x12, 0xFC, 0x53, 0x94, 0xC3, 0x7C,
                                           0x00, 0x04, 0xFF, 0xFC, 0x04, 0x0C, 0xAC, 0x36, 0x42,
                                           0x00, 0xCD, 0xCB, 0xB8, 0x33, 0x4C, 0x88, 0x4F};

TEST(RuuviBLETest, RAWv2) {
  auto res = parse_ruuvi(device_from(RAWV2));
  ASSERT_TRUE(res.has_value());
  EXPECT_FLOAT_EQ(res->temperature.value_or(NAN), 24.3f);
  EXPECT_FLOAT_EQ(res->humidity.value_or(NAN), 53.49f);
  EXPECT_FLOAT_EQ(res->pressure.value_or(NAN), 1000.44f);
  EXPECT_FLOAT_EQ(res->battery_voltage.value_or(NAN), 2.977f);
  EXPECT_FLOAT_EQ(res->tx_power.value_or(NAN), 4.0f);
  EXPECT_FLOAT_EQ(res->movement_counter.value_or(NAN), 66.0f);
  EXPECT_FLOAT_EQ(res->measurement_sequence_number.value_or(NAN), 205.0f);
}

// Records with the Ruuvi company ID but too short to hold a frame are ignored, without reading past them
TEST(RuuviBLETest, ShortRecordsRejected) {
  const std::vector<std::vector<uint8_t>> records = {
      {0x99, 0x04},                                          // no payload
      {0x99, 0x04, 0x03},                                    // RAWv1 type byte only
      {0x99, 0x04, 0x05},                                    // RAWv2 type byte only
      std::vector<uint8_t>(RAWV2.begin(), RAWV2.end() - 1),  // RAWv2 one byte short
  };
  for (const auto &record : records) {
    EXPECT_FALSE(parse_ruuvi(device_from(record)).has_value()) << "record size " << record.size();
  }
}

}  // namespace esphome::ruuvi_ble::testing
