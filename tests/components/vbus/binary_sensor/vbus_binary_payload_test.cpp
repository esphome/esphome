#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/vbus/binary_sensor/vbus_binary_sensor.h"

namespace esphome::vbus::testing {
namespace {

TEST(VBusBinarySensorTest, RejectsShortPayloadAndDecodesMaskedBits) {
  DeltaSolBSensor listener(LOG_STR("test"), 16);
  binary_sensor::BinarySensor bit0;
  binary_sensor::BinarySensor bit5;
  binary_sensor::BinarySensor other_byte;
  const DeltaSolBSensor::Field fields[] = {{&bit0, 15, 0x01}, {&bit5, 15, 0x20}, {&other_byte, 10, 0x01}};
  listener.set_fields(fields);

  std::vector<uint8_t> payload(15);
  listener.on_message(0x0100, 0x4221, 0x0010, payload);
  EXPECT_FALSE(bit0.has_state());

  payload.resize(16);
  payload[15] = 0x21;
  listener.on_message(0x0100, 0x4221, 0x0010, payload);
  ASSERT_TRUE(bit0.has_state());
  EXPECT_TRUE(bit0.state);
  ASSERT_TRUE(bit5.has_state());
  EXPECT_TRUE(bit5.state);
  ASSERT_TRUE(other_byte.has_state());
  EXPECT_FALSE(other_byte.state);

  payload[15] = 0x1e;
  listener.on_message(0x0100, 0x4221, 0x0010, payload);
  EXPECT_FALSE(bit0.state);
  EXPECT_FALSE(bit5.state);
}

TEST(VBusCustomBSensorTest, EachEntityParsesThePayload) {
  VBusCustomSubBSensor first;
  VBusCustomSubBSensor second;
  first.set_message_parser([](const std::vector<uint8_t> &x) -> bool { return x[0] & 1; });
  second.set_message_parser([](const std::vector<uint8_t> &x) -> bool { return x[1] & 1; });
  VBusCustomBSensor listener;
  listener.set_entities({&first, &second});

  listener.on_message(0x0100, 0x1121, 0x0010, {0x01, 0x00});
  ASSERT_TRUE(first.has_state());
  EXPECT_TRUE(first.state);
  ASSERT_TRUE(second.has_state());
  EXPECT_FALSE(second.state);
}

}  // namespace
}  // namespace esphome::vbus::testing
