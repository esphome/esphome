#include <gtest/gtest.h>

#include <cmath>
#include <vector>

#include "esphome/components/vbus/sensor/vbus_sensor.h"

namespace esphome::vbus::testing {
namespace {

TEST(VBusSensorTest, RejectsShortPayloadAndPublishesNextCompletePayload) {
  DeltaSolCS2Sensor listener;
  sensor::Sensor pump_speed;
  listener.set_pump_speed_sensor(&pump_speed);

  std::vector<uint8_t> payload(28);
  payload[12] = 42;
  listener.on_message(0x0100, 0x1121, 0x0010, payload);
  EXPECT_FALSE(pump_speed.has_state());

  payload.resize(32);
  listener.on_message(0x0100, 0x1121, 0x0010, payload);
  ASSERT_TRUE(pump_speed.has_state());
  EXPECT_FLOAT_EQ(pump_speed.state, 42.0f);
}

// An on_value automation that reads another sensor sees that sensor's value from the same telegram
// when it is published first, so the publish order of each model must not change.
TEST(VBusSensorTest, CS4PublishesTemperature5BeforePumpSpeed) {
  DeltaSolCS4Sensor listener;
  sensor::Sensor temperature_5;
  sensor::Sensor pump_speed;
  listener.set_temperature_5_sensor(&temperature_5);
  listener.set_pump_speed_1_sensor(&pump_speed);
  float seen = NAN;
  pump_speed.add_on_state_callback([&](float) { seen = temperature_5.state; });

  std::vector<uint8_t> payload(40);
  payload[36] = 123;  // 12.3 °C
  listener.on_message(0x0100, 0x1122, 0x0010, payload);
  EXPECT_FLOAT_EQ(seen, 12.3f);
}

TEST(VBusSensorTest, BSPlusPublishesHeatQuantityBeforeTime) {
  DeltaSolBSPlusSensor listener;
  sensor::Sensor heat_quantity;
  sensor::Sensor time;
  listener.set_heat_quantity_sensor(&heat_quantity);
  listener.set_time_sensor(&time);
  float seen = NAN;
  time.add_on_state_callback([&](float) { seen = heat_quantity.state; });

  std::vector<uint8_t> payload(28);
  payload[20] = 42;  // 42 Wh
  listener.on_message(0x0100, 0x4221, 0x0010, payload);
  EXPECT_FLOAT_EQ(seen, 42.0f);
}

// The ways the models encode heat quantity, all little endian 16 bit words.
enum class HeatEncoding : uint8_t {
  HEAT_ENCODING_WH_KWH_MWH,  // three words: Wh, kWh and MWh
  HEAT_ENCODING_WH_KWH,      // two words: Wh and kWh
  HEAT_ENCODING_U32,         // one 32 bit Wh counter, low word first
};

struct ModelCase {
  const char *name;
  void (*send)(sensor::Sensor *heat_quantity, std::vector<uint8_t> &short_payload, std::vector<uint8_t> &payload,
               bool &state_after_short);
  size_t min_size;
  size_t heat_offset;
  HeatEncoding encoding;
};

// Sends the short payload, records whether it published, then sends the complete one. The listener is
// held by its own type because VBusListener has no virtual destructor.
template<typename T>
void send_model(sensor::Sensor *heat_quantity, std::vector<uint8_t> &short_payload, std::vector<uint8_t> &payload,
                bool &state_after_short) {
  T listener;
  listener.set_heat_quantity_sensor(heat_quantity);
  listener.on_message(0x0100, 0x1121, 0x0010, short_payload);
  state_after_short = heat_quantity->has_state();
  listener.on_message(0x0100, 0x1121, 0x0010, payload);
}

void put_u16(std::vector<uint8_t> &payload, size_t offset, uint16_t value) {
  payload[offset] = value & 0xff;
  payload[offset + 1] = value >> 8;
}

class VBusSensorModelTest : public ::testing::TestWithParam<ModelCase> {};

// Every word is nonzero so a wrong offset, byte order or word weight changes the result.
// The expected values stay below 2^24, so the float compare is exact.
TEST_P(VBusSensorModelTest, RejectsPayloadOneByteShortAndDecodesHeatQuantity) {
  const ModelCase &model = GetParam();
  sensor::Sensor heat_quantity;
  std::vector<uint8_t> payload(model.min_size);
  float expected = 0.0f;
  switch (model.encoding) {
    case HeatEncoding::HEAT_ENCODING_WH_KWH_MWH:
      put_u16(payload, model.heat_offset, 123);
      put_u16(payload, model.heat_offset + 2, 456);
      put_u16(payload, model.heat_offset + 4, 7);
      expected = 7456123.0f;
      break;
    case HeatEncoding::HEAT_ENCODING_WH_KWH:
      put_u16(payload, model.heat_offset, 123);
      put_u16(payload, model.heat_offset + 2, 456);
      expected = 456123.0f;
      break;
    case HeatEncoding::HEAT_ENCODING_U32:
      put_u16(payload, model.heat_offset, 0x5678);
      put_u16(payload, model.heat_offset + 2, 0x0012);
      expected = 1201784.0f;  // 0x00125678
      break;
  }

  std::vector<uint8_t> short_payload(payload.begin(), payload.end() - 1);
  bool state_after_short = true;
  model.send(&heat_quantity, short_payload, payload, state_after_short);
  EXPECT_FALSE(state_after_short);
  ASSERT_TRUE(heat_quantity.has_state());
  EXPECT_FLOAT_EQ(heat_quantity.state, expected);
}

INSTANTIATE_TEST_SUITE_P(
    AllModels, VBusSensorModelTest,
    ::testing::Values(ModelCase{"BSPlus", send_model<DeltaSolBSPlusSensor>, 28, 20,
                                HeatEncoding::HEAT_ENCODING_WH_KWH_MWH},
                      ModelCase{"BS2009", send_model<DeltaSolBS2009Sensor>, 34, 28, HeatEncoding::HEAT_ENCODING_WH_KWH},
                      ModelCase{"C", send_model<DeltaSolCSensor>, 24, 16, HeatEncoding::HEAT_ENCODING_WH_KWH_MWH},
                      ModelCase{"CS2", send_model<DeltaSolCS2Sensor>, 30, 24, HeatEncoding::HEAT_ENCODING_U32},
                      ModelCase{"CS4", send_model<DeltaSolCS4Sensor>, 40, 28, HeatEncoding::HEAT_ENCODING_U32},
                      ModelCase{"CSPlus", send_model<DeltaSolCSPlusSensor>, 40, 28, HeatEncoding::HEAT_ENCODING_U32},
                      ModelCase{"BS2", send_model<DeltaSolBS2Sensor>, 26, 16, HeatEncoding::HEAT_ENCODING_WH_KWH_MWH}),
    [](const ::testing::TestParamInfo<ModelCase> &info) { return std::string(info.param.name); });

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
