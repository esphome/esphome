#include <gtest/gtest.h>

#include <cmath>
#include <vector>

#include "esphome/components/vbus/sensor/vbus_sensor.h"

namespace esphome::vbus::testing {
namespace {

void put_u16(std::vector<uint8_t> &payload, size_t offset, uint16_t value) {
  payload[offset] = value & 0xff;
  payload[offset + 1] = value >> 8;
}

TEST(VBusSensorTest, RejectsShortPayloadAndPublishesNextCompletePayload) {
  DeltaSolSensor listener(LOG_STR("test"), 30, 1);
  sensor::Sensor pump_speed;
  listener.add_field(&pump_speed, 12, SensorFormat::SENSOR_FORMAT_U8);

  std::vector<uint8_t> payload(29);
  payload[12] = 42;
  listener.on_message(0x0100, 0x1121, 0x0010, payload);
  EXPECT_FALSE(pump_speed.has_state());

  payload.resize(30);
  listener.on_message(0x0100, 0x1121, 0x0010, payload);
  ASSERT_TRUE(pump_speed.has_state());
  EXPECT_FLOAT_EQ(pump_speed.state, 42.0f);
}

// Fields are published in the order code generation adds them, which is the model table's order.
TEST(VBusSensorTest, PublishesFieldsInTheOrderAdded) {
  DeltaSolSensor listener(LOG_STR("test"), 4, 2);
  sensor::Sensor first;
  sensor::Sensor second;
  listener.add_field(&first, 2, SensorFormat::SENSOR_FORMAT_U8);
  listener.add_field(&second, 0, SensorFormat::SENSOR_FORMAT_U8);
  float seen = NAN;
  second.add_on_state_callback([&](float) { seen = first.state; });

  std::vector<uint8_t> payload{7, 0, 42, 0};
  listener.on_message(0x0100, 0x1121, 0x0010, payload);
  EXPECT_FLOAT_EQ(seen, 42.0f);
}

struct FormatCase {
  const char *name;
  SensorFormat format;
  std::vector<uint16_t> words;  // written from offset 2, so an offset error changes the result
  float expected;
};

class VBusSensorFormatTest : public ::testing::TestWithParam<FormatCase> {};

// Every word is nonzero so a wrong byte order or word weight changes the result.
// The expected values stay below 2^24, so the float compare is exact.
TEST_P(VBusSensorFormatTest, DecodesField) {
  const FormatCase &test = GetParam();
  std::vector<uint8_t> payload(2 + test.words.size() * 2);
  for (size_t i = 0; i < test.words.size(); i++)
    put_u16(payload, 2 + i * 2, test.words[i]);

  DeltaSolSensor listener(LOG_STR("test"), payload.size(), 1);
  sensor::Sensor value;
  listener.add_field(&value, 2, test.format);
  listener.on_message(0x0100, 0x1121, 0x0010, payload);
  ASSERT_TRUE(value.has_state());
  EXPECT_FLOAT_EQ(value.state, test.expected);
}

INSTANTIATE_TEST_SUITE_P(
    AllFormats, VBusSensorFormatTest,
    ::testing::Values(FormatCase{"U8", SensorFormat::SENSOR_FORMAT_U8, {0x1234}, 0x34},
                      FormatCase{"U16", SensorFormat::SENSOR_FORMAT_U16, {0xbeef}, 0xbeef},
                      FormatCase{"Tenths", SensorFormat::SENSOR_FORMAT_I16_TENTHS, {0xff85}, -12.3f},
                      FormatCase{"Hundredths", SensorFormat::SENSOR_FORMAT_U16_HUNDREDTHS, {225}, 2.25f},
                      FormatCase{"WhKWhMWh", SensorFormat::SENSOR_FORMAT_WH_KWH_MWH, {123, 456, 7}, 7456123.0f},
                      FormatCase{"WhKWh", SensorFormat::SENSOR_FORMAT_WH_KWH, {123, 456}, 456123.0f},
                      FormatCase{"U32", SensorFormat::SENSOR_FORMAT_U32, {0x5678, 0x0012}, 1201784.0f}),
    [](const ::testing::TestParamInfo<FormatCase> &info) { return std::string(info.param.name); });

TEST(VBusCustomSensorTest, EachEntityParsesThePayload) {
  VBusCustomSubSensor first;
  VBusCustomSubSensor second;
  first.set_message_parser([](const std::vector<uint8_t> &x) -> float { return x[0]; });
  second.set_message_parser([](const std::vector<uint8_t> &x) -> float { return x[1] * 0.5f; });
  VBusCustomSensor listener;
  listener.set_entities({&first, &second});

  listener.on_message(0x0100, 0x1121, 0x0010, {7, 9});
  ASSERT_TRUE(first.has_state());
  EXPECT_FLOAT_EQ(first.state, 7.0f);
  ASSERT_TRUE(second.has_state());
  EXPECT_FLOAT_EQ(second.state, 4.5f);
}

}  // namespace
}  // namespace esphome::vbus::testing
