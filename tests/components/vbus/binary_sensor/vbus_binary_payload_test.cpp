#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/vbus/binary_sensor/vbus_binary_sensor.h"

namespace esphome::vbus::testing {
namespace {

struct BinaryModelCase {
  const char *name;
  void (*send)(binary_sensor::BinarySensor *s1_error, binary_sensor::BinarySensor *s2_error,
               std::vector<uint8_t> &short_payload, std::vector<uint8_t> &payload, bool &state_after_short);
  size_t min_size;
  size_t errors_offset;
};

// Sends the short payload, records whether it published, then sends the complete one. The listener is
// held by its own type because VBusListener has no virtual destructor.
template<typename T>
void send_model(binary_sensor::BinarySensor *s1_error, binary_sensor::BinarySensor *s2_error,
                std::vector<uint8_t> &short_payload, std::vector<uint8_t> &payload, bool &state_after_short) {
  T listener;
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
  model.send(&s1_error, &s2_error, short_payload, payload, state_after_short);
  EXPECT_FALSE(state_after_short);
  ASSERT_TRUE(s1_error.has_state());
  EXPECT_TRUE(s1_error.state);
  ASSERT_TRUE(s2_error.has_state());
  EXPECT_FALSE(s2_error.state);
}

INSTANTIATE_TEST_SUITE_P(AllModels, VBusBinarySensorModelTest,
                         ::testing::Values(BinaryModelCase{"BSPlus", send_model<DeltaSolBSPlusBSensor>, 16, 11},
                                           BinaryModelCase{"BS2009", send_model<DeltaSolBS2009BSensor>, 26, 20},
                                           BinaryModelCase{"C", send_model<DeltaSolCBSensor>, 11, 10},
                                           BinaryModelCase{"CS2", send_model<DeltaSolCS2BSensor>, 19, 18},
                                           BinaryModelCase{"CS4", send_model<DeltaSolCS4BSensor>, 21, 20},
                                           BinaryModelCase{"CSPlus", send_model<DeltaSolCSPlusBSensor>, 21, 20},
                                           BinaryModelCase{"BS2", send_model<DeltaSolBS2BSensor>, 11, 10}),
                         [](const ::testing::TestParamInfo<BinaryModelCase> &info) {
                           return std::string(info.param.name);
                         });

}  // namespace
}  // namespace esphome::vbus::testing
