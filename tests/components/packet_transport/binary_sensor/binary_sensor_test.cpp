#include <cmath>
#include "../common.h"
#include "esphome/core/hal.h"

namespace esphome::packet_transport::testing {

TEST(PacketTransportBinarySensorTest, AddBinarySensor) {
  TestablePacketTransport transport;
  binary_sensor::BinarySensor bs;
  transport.set_binary_sensor_count(1);
  transport.add_binary_sensor("motion", &bs);
  ASSERT_EQ(transport.binary_sensors_.size(), 1u);
  EXPECT_STREQ(transport.binary_sensors_[0].id, "motion");
  EXPECT_EQ(transport.binary_sensors_[0].sensor, &bs);
}

TEST(PacketTransportBinarySensorTest, AddRemoteBinarySensor) {
  TestablePacketTransport transport;
  binary_sensor::BinarySensor bs;
  transport.add_remote_binary_sensor("host1", "remote_motion", &bs);
  ASSERT_EQ(transport.remote_binary_sensors_.size(), 1u);
  const Provider *provider = transport.find_provider_("host1");
  ASSERT_NE(provider, nullptr);
  EXPECT_EQ(transport.remote_binary_sensors_[0].provider, provider);
  EXPECT_STREQ(transport.remote_binary_sensors_[0].id, "remote_motion");
  EXPECT_EQ(transport.remote_binary_sensors_[0].sensor, &bs);
}

TEST(PacketTransportBinarySensorTest, UnencryptedBinarySensorRoundTrip) {
  TestablePacketTransport encoder;
  encoder.init_for_test("sender");
  binary_sensor::BinarySensor local_bs;
  local_bs.state = true;
  encoder.set_binary_sensor_count(1);
  encoder.add_binary_sensor("motion", &local_bs);

  encoder.send_data_(true);
  ASSERT_EQ(encoder.sent_packets.size(), 1u);

  TestablePacketTransport decoder;
  decoder.init_for_test("receiver");
  binary_sensor::BinarySensor remote_bs;
  decoder.add_remote_binary_sensor("sender", "motion", &remote_bs);

  auto &packet = encoder.sent_packets[0];
  decoder.process_({packet.data(), packet.size()});
  EXPECT_TRUE(remote_bs.state);
}

TEST(PacketTransportBinarySensorTest, MultipleSensorsRoundTrip) {
  TestablePacketTransport encoder;
  encoder.init_for_test("sender");

  sensor::Sensor s1, s2;
  s1.state = 10.0f;
  s2.state = 20.0f;
  encoder.set_sensor_count(2);
  encoder.add_sensor("s1", &s1);
  encoder.add_sensor("s2", &s2);

  binary_sensor::BinarySensor bs1;
  bs1.state = true;
  encoder.set_binary_sensor_count(1);
  encoder.add_binary_sensor("bs1", &bs1);

  encoder.send_data_(true);
  ASSERT_EQ(encoder.sent_packets.size(), 1u);

  TestablePacketTransport decoder;
  decoder.init_for_test("receiver");
  sensor::Sensor rs1, rs2;
  binary_sensor::BinarySensor rbs1;
  rs1.state = -999.0f;
  rs2.state = -999.0f;
  decoder.add_remote_sensor("sender", "s1", &rs1);
  decoder.add_remote_sensor("sender", "s2", &rs2);
  decoder.add_remote_binary_sensor("sender", "bs1", &rbs1);

  auto &packet = encoder.sent_packets[0];
  decoder.process_({packet.data(), packet.size()});

  EXPECT_FLOAT_EQ(rs1.state, 10.0f);
  EXPECT_FLOAT_EQ(rs2.state, 20.0f);
  EXPECT_TRUE(rbs1.state);
}

// Every entity subscribed to the same remote id of a provider gets each value, not only the last one added
TEST(PacketTransportBinarySensorTest, DuplicateSubscribersAllUpdate) {
  TestablePacketTransport encoder;
  encoder.init_for_test("sender");
  sensor::Sensor local_value;
  local_value.state = 3.5f;
  encoder.set_sensor_count(1);
  encoder.add_sensor("value", &local_value);
  binary_sensor::BinarySensor local_flag;
  local_flag.state = true;
  encoder.set_binary_sensor_count(1);
  encoder.add_binary_sensor("flag", &local_flag);
  encoder.send_data_(true);
  ASSERT_EQ(encoder.sent_packets.size(), 1u);

  TestablePacketTransport decoder;
  decoder.init_for_test("receiver");
  sensor::Sensor value_a, value_b;
  binary_sensor::BinarySensor flag_a, flag_b;
  decoder.add_remote_sensor("sender", "value", &value_a);
  decoder.add_remote_sensor("sender", "value", &value_b);
  decoder.add_remote_binary_sensor("sender", "flag", &flag_a);
  decoder.add_remote_binary_sensor("sender", "flag", &flag_b);
  EXPECT_EQ(decoder.providers_.size(), 1u);

  auto &packet = encoder.sent_packets[0];
  decoder.process_({packet.data(), packet.size()});
  EXPECT_FLOAT_EQ(value_a.state, 3.5f);
  EXPECT_FLOAT_EQ(value_b.state, 3.5f);
  EXPECT_TRUE(flag_a.state);
  EXPECT_TRUE(flag_b.state);
}

// update() invalidates the entities and sets the status of the provider whose ping answer expired only;
// a provider that answered recently keeps its values and its status goes back online.
TEST(PacketTransportBinarySensorTest, UpdateInvalidatesOnlyTheExpiredProvider) {
  static constexpr uint32_t RECYCLE_TIME_S = 10;
  TestablePacketTransport transport;
  transport.set_ping_pong_enable(true);
  transport.set_ping_pong_recycle_time(RECYCLE_TIME_S);
  sensor::Sensor expired_value, fresh_value;
  binary_sensor::BinarySensor expired_flag, fresh_flag, expired_status, fresh_status;
  transport.add_remote_sensor("expired", "value", &expired_value);
  transport.add_remote_binary_sensor("expired", "flag", &expired_flag);
  transport.add_remote_sensor("fresh", "value", &fresh_value);
  transport.add_remote_binary_sensor("fresh", "flag", &fresh_flag);
  transport.set_provider_status_sensor("expired", &expired_status);
  transport.set_provider_status_sensor("fresh", &fresh_status);
  expired_value.publish_state(1.0f);
  fresh_value.publish_state(2.0f);
  expired_flag.publish_state(true);
  fresh_flag.publish_state(true);
  expired_status.publish_state(true);
  fresh_status.publish_state(false);

  Provider *expired = transport.find_provider_("expired");
  Provider *fresh = transport.find_provider_("fresh");
  ASSERT_NE(expired, nullptr);
  ASSERT_NE(fresh, nullptr);
  const uint32_t now = millis();
  expired->last_key_response_time = now - RECYCLE_TIME_S * 2000u - 1000u;
  fresh->last_key_response_time = now;
  transport.update();

  EXPECT_TRUE(std::isnan(expired_value.state));
  EXPECT_FALSE(expired_flag.has_state());
  EXPECT_FALSE(expired_status.state);
  EXPECT_FLOAT_EQ(fresh_value.state, 2.0f);
  EXPECT_TRUE(fresh_flag.has_state());
  EXPECT_TRUE(fresh_flag.state);
  EXPECT_TRUE(fresh_status.state);
}

}  // namespace esphome::packet_transport::testing
