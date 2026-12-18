#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/vbus/binary_sensor/vbus_binary_sensor.h"

namespace esphome::vbus::testing {
namespace {

struct BinaryModelCase {
  const char *name;
  void (*send)(uint8_t errors_offset, binary_sensor::BinarySensor *s1_error, binary_sensor::BinarySensor *s2_error,
               std::vector<uint8_t> &short_payload, std::vector<uint8_t> &payload, bool &state_after_short);
  size_t min_size;
  uint8_t errors_offset;
};

// Sends the short payload, records whether it published, then sends the complete one. The listener is
// held by its own type because VBusListener has no virtual destructor.
template<typename T>
void send_model(uint8_t errors_offset, binary_sensor::BinarySensor *s1_error, binary_sensor::BinarySensor *s2_error,
                std::vector<uint8_t> &short_payload, std::vector<uint8_t> &payload, bool &state_after_short) {
  T listener(LOG_STR("test"), errors_offset);
  listener.set_sensor1_error_binary_sensor(s1_error);
  listener.set_sensor2_error_binary_sensor(s2_error);
  listener.on_message(0x0100, 0x1121, 0x0010, short_payload);
  state_after_short = s1_error->has_state() || s2_error->has_state();
  listener.on_message(0x0100, 0x1121, 0x0010, payload);
}

class VBusBinarySensorModelTest : public ::testing::TestWithParam<BinaryModelCase> {};

TEST_P(VBusBinarySensorModelTest, RejectsPayloadOneByteShortAndDecodesSensorErrors) {
  const BinaryModelCase &model = GetParam();
  binary_sensor::BinarySensor s1_error;
  binary_sensor::BinarySensor s2_error;

  std::vector<uint8_t> payload(model.min_size);
  payload[model.errors_offset] = 0x01;

  std::vector<uint8_t> short_payload(payload.begin(), payload.end() - 1);
  bool state_after_short = true;
  model.send(model.errors_offset, &s1_error, &s2_error, short_payload, payload, state_after_short);
  EXPECT_FALSE(state_after_short);
  ASSERT_TRUE(s1_error.has_state());
  EXPECT_TRUE(s1_error.state);
  ASSERT_TRUE(s2_error.has_state());
  EXPECT_FALSE(s2_error.state);
}

INSTANTIATE_TEST_SUITE_P(AllModels, VBusBinarySensorModelTest,
                         ::testing::Values(BinaryModelCase{"BSPlus", send_model<DeltaSolBSPlusBSensor>, 16, 11},
                                           BinaryModelCase{"BS2009", send_model<DeltaSolBS2009BSensor>, 26, 20},
                                           // C and BS2 report the flags at 10, CS2 at 18, CS4 and CS Plus at 20
                                           BinaryModelCase{"ErrorsAt10", send_model<DeltaSolBSensor>, 11, 10},
                                           BinaryModelCase{"ErrorsAt18", send_model<DeltaSolBSensor>, 19, 18},
                                           BinaryModelCase{"ErrorsAt20", send_model<DeltaSolBSensor>, 21, 20}),
                         [](const ::testing::TestParamInfo<BinaryModelCase> &info) {
                           return std::string(info.param.name);
                         });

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
