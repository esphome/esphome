#include "../common.h"

namespace esphome::packet_transport::testing {

TEST(PacketTransportSensorTest, AddSensor) {
  TestablePacketTransport transport;
  sensor::Sensor s;
  transport.set_sensor_count(1);
  transport.add_sensor("temp", &s);
  ASSERT_EQ(transport.sensors_.size(), 1u);
  EXPECT_STREQ(transport.sensors_[0].id, "temp");
  EXPECT_EQ(transport.sensors_[0].sensor, &s);
  EXPECT_TRUE(transport.sensors_[0].updated);
}

TEST(PacketTransportSensorTest, AddRemoteSensor) {
  TestablePacketTransport transport;
  sensor::Sensor s;
  transport.add_remote_sensor("host1", "remote_temp", &s);
  ASSERT_EQ(transport.remote_sensors_.size(), 1u);
  const Provider *provider = transport.find_provider_("host1");
  ASSERT_NE(provider, nullptr);
  EXPECT_EQ(transport.remote_sensors_[0].provider, provider);
  EXPECT_STREQ(transport.remote_sensors_[0].id, "remote_temp");
  EXPECT_EQ(transport.remote_sensors_[0].sensor, &s);
}

TEST(PacketTransportSensorTest, UnencryptedSensorRoundTrip) {
  // Encoder
  TestablePacketTransport encoder;
  encoder.init_for_test("sender");
  sensor::Sensor local_sensor;
  local_sensor.state = 42.5f;
  encoder.set_sensor_count(1);
  encoder.add_sensor("temp", &local_sensor);

  encoder.send_data_(true);
  ASSERT_EQ(encoder.sent_packets.size(), 1u);

  // Decoder
  TestablePacketTransport decoder;
  decoder.init_for_test("receiver");
  sensor::Sensor remote_sensor;
  remote_sensor.state = -999.0f;  // sentinel
  decoder.add_remote_sensor("sender", "temp", &remote_sensor);

  auto &packet = encoder.sent_packets[0];
  decoder.process_({packet.data(), packet.size()});
  EXPECT_FLOAT_EQ(remote_sensor.state, 42.5f);
}

TEST(PacketTransportSensorTest, EncryptedSensorRoundTrip) {
  Key key{0, 1, 2, 3, 4, 5, 6, 7};

  TestablePacketTransport encoder;
  encoder.init_for_test("sender");
  encoder.set_encryption_key(key.data());
  sensor::Sensor local_sensor;
  local_sensor.state = 99.9f;
  encoder.set_sensor_count(1);
  encoder.add_sensor("temp", &local_sensor);
  encoder.send_data_(true);
  ASSERT_EQ(encoder.sent_packets.size(), 1u);
  const auto &packet = encoder.sent_packets[0];

  TestablePacketTransport decoder;
  decoder.init_for_test("receiver");
  // A radio whose current mode sends smaller packets than it can receive, e.g. sx127x in FSK switching to LoRa
  decoder.max_packet_size = 4;
  decoder.max_receive_size = 512;
  sensor::Sensor remote_sensor;
  decoder.add_remote_sensor("sender", "temp", &remote_sensor);
  decoder.set_provider_encryption("sender", key.data());
  ASSERT_TRUE(decoder.init_decrypt_buffer_());

  // Other listeners share the radio's or socket's buffer, so it must stay as received; offset 1 is misaligned
  alignas(uint32_t) uint8_t shared[600];
  for (size_t offset : {0u, 1u}) {
    remote_sensor.state = -999.0f;
    memcpy(shared + offset, packet.data(), packet.size());
    decoder.process_({shared + offset, packet.size()});
    EXPECT_FLOAT_EQ(remote_sensor.state, 99.9f) << offset;
    EXPECT_EQ(memcmp(shared + offset, packet.data(), packet.size()), 0) << offset;
  }
}

TEST(PacketTransportSensorTest, SendDataOnlyUpdated) {
  TestablePacketTransport encoder;
  encoder.init_for_test("sender");

  sensor::Sensor s1, s2;
  s1.state = 1.0f;
  s2.state = 2.0f;
  encoder.set_sensor_count(2);
  encoder.add_sensor("s1", &s1);
  encoder.add_sensor("s2", &s2);

  // Mark s1 as not updated, only s2 as updated
  encoder.sensors_[0].updated = false;
  encoder.sensors_[1].updated = true;

  encoder.send_data_(false);
  ASSERT_EQ(encoder.sent_packets.size(), 1u);

  TestablePacketTransport decoder;
  decoder.init_for_test("receiver");
  sensor::Sensor rs1, rs2;
  rs1.state = -999.0f;
  rs2.state = -999.0f;
  decoder.add_remote_sensor("sender", "s1", &rs1);
  decoder.add_remote_sensor("sender", "s2", &rs2);

  auto &packet = encoder.sent_packets[0];
  decoder.process_({packet.data(), packet.size()});

  EXPECT_FLOAT_EQ(rs1.state, -999.0f);  // not updated, not sent
  EXPECT_FLOAT_EQ(rs2.state, 2.0f);     // updated, sent
}

TEST(PacketTransportSensorTest, PingKeyIncludedInTransmittedPacket) {
  Key key = make_key(0xBBBBBBBB);

  // Responder: encrypted, owns a sensor
  TestablePacketTransport responder;
  responder.init_for_test("responder");
  responder.set_encryption_key(key.data());
  sensor::Sensor local_sensor;
  local_sensor.state = 77.7f;
  responder.set_sensor_count(1);
  responder.add_sensor("temp", &local_sensor);

  // Requester sends a MAGIC_PING that the responder processes
  auto ping = build_ping_packet("requester", 0xDEADBEEF);
  responder.process_({ping.data(), ping.size()});
  ASSERT_EQ(responder.ping_keys_.size(), 1u);

  // Responder sends sensor data — ping key should be embedded
  responder.send_data_(true);
  ASSERT_EQ(responder.sent_packets.size(), 1u);

  // Requester: encrypted provider, ping-pong enabled, expects key 0xDEADBEEF
  TestablePacketTransport requester;
  requester.init_for_test("requester");
  requester.set_ping_pong_enable(true);
  requester.ping_key_ = 0xDEADBEEF;
  sensor::Sensor remote_sensor;
  remote_sensor.state = -999.0f;
  requester.add_remote_sensor("responder", "temp", &remote_sensor);
  requester.set_provider_encryption("responder", key.data());
  ASSERT_TRUE(requester.init_decrypt_buffer_());

  // The requester decrypts the packet and finds its ping key echoed back,
  // which gates the sensor data — if the key is missing, data is blocked.
  auto &packet = responder.sent_packets[0];
  requester.process_({packet.data(), packet.size()});
  EXPECT_FLOAT_EQ(remote_sensor.state, 77.7f);
}

TEST(PacketTransportSensorTest, MissingPingKeyBlocksSensorData) {
  Key key = make_key(0xBBBBBBBB);

  // Responder sends data WITHOUT receiving any MAGIC_PING first — no ping keys
  TestablePacketTransport responder;
  responder.init_for_test("responder");
  responder.set_encryption_key(key.data());
  sensor::Sensor local_sensor;
  local_sensor.state = 77.7f;
  responder.set_sensor_count(1);
  responder.add_sensor("temp", &local_sensor);
  responder.send_data_(true);
  ASSERT_EQ(responder.sent_packets.size(), 1u);

  // Requester with ping-pong enabled expects a key that isn't in the packet
  TestablePacketTransport requester;
  requester.init_for_test("requester");
  requester.set_ping_pong_enable(true);
  requester.ping_key_ = 0xDEADBEEF;
  sensor::Sensor remote_sensor;
  remote_sensor.state = -999.0f;
  requester.add_remote_sensor("responder", "temp", &remote_sensor);
  requester.set_provider_encryption("responder", key.data());
  ASSERT_TRUE(requester.init_decrypt_buffer_());

  auto &packet = responder.sent_packets[0];
  requester.process_({packet.data(), packet.size()});
  EXPECT_FLOAT_EQ(remote_sensor.state, -999.0f);  // blocked — ping key not found
}

TEST(PacketTransportSensorTest, DecryptBufferCapacity) {
  Key key = make_key(0x5A5A5A5A);
  TestablePacketTransport encoder;
  encoder.init_for_test("sender");
  encoder.set_encryption_key(key.data());
  sensor::Sensor s1, s2;
  s1.state = 1.5f;
  s2.state = 2.5f;
  encoder.set_sensor_count(2);
  encoder.add_sensor("t1", &s1);
  encoder.add_sensor("t2", &s2);
  encoder.sensors_[1].updated = false;
  encoder.send_data_(false);  // t1 only
  encoder.sensors_[1].updated = true;
  encoder.send_data_(true);  // t1 and t2, one word or more longer
  ASSERT_EQ(encoder.sent_packets.size(), 2u);
  const auto &small = encoder.sent_packets[0];
  const auto large = encoder.sent_packets[1];
  const size_t header_len = (encoder.header_.size() + 3) & ~size_t{3};
  ASSERT_GT(large.size(), small.size());

  TestablePacketTransport decoder;
  decoder.init_for_test("receiver");
  decoder.max_receive_size = small.size() - header_len;  // exactly the small payload
  sensor::Sensor r1;
  decoder.add_remote_sensor("sender", "t1", &r1);
  decoder.set_provider_encryption("sender", key.data());
  ASSERT_TRUE(decoder.init_decrypt_buffer_());
  ASSERT_EQ(decoder.decrypt_words_ * 4u, small.size() - header_len);

  r1.state = -999.0f;
  auto oversized = large;
  decoder.process_({oversized.data(), oversized.size()});
  EXPECT_FLOAT_EQ(r1.state, -999.0f);
  EXPECT_EQ(oversized, large);

  decoder.process_({small.data(), small.size()});
  EXPECT_FLOAT_EQ(r1.state, 1.5f);
}

// Only the provider whose name matches exactly gets the value; sensors of other providers with the same id stay put
TEST(PacketTransportSensorTest, RemoteSensorMatchesExactProvider) {
  sensor::Sensor local_sensor;
  local_sensor.state = 7.0f;
  auto send_from = [&local_sensor](const char *name) {
    TestablePacketTransport encoder;
    encoder.init_for_test(name);
    encoder.set_sensor_count(1);
    encoder.add_sensor("temp", &local_sensor);
    encoder.send_data_(true);
    return encoder.sent_packets.at(0);
  };

  TestablePacketTransport decoder;
  decoder.init_for_test("receiver");
  sensor::Sensor from_sender, from_sender2;
  from_sender.state = from_sender2.state = -999.0f;
  decoder.add_remote_sensor("sender", "temp", &from_sender);
  decoder.add_remote_sensor("sender2", "temp", &from_sender2);

  for (const char *name : {"sende", "sender22", "unknown"}) {
    auto packet = send_from(name);
    decoder.process_({packet.data(), packet.size()});
  }
  EXPECT_FLOAT_EQ(from_sender.state, -999.0f);
  EXPECT_FLOAT_EQ(from_sender2.state, -999.0f);

  auto packet = send_from("sender2");
  decoder.process_({packet.data(), packet.size()});
  EXPECT_FLOAT_EQ(from_sender.state, -999.0f);
  EXPECT_FLOAT_EQ(from_sender2.state, 7.0f);
}

TEST(PacketTransportSensorTest, NoDecryptBufferWithoutEncryptedProvider) {
  TestablePacketTransport transport;
  transport.init_for_test("receiver");
  sensor::Sensor r;
  transport.add_remote_sensor("sender", "temp", &r);
  ASSERT_TRUE(transport.init_decrypt_buffer_());
  EXPECT_EQ(transport.decrypt_buffer_, nullptr);
  EXPECT_EQ(transport.decrypt_words_, 0u);
}

TEST(PacketTransportSensorTest, FailedTransportIgnoresPackets) {
  TestablePacketTransport encoder;
  encoder.init_for_test("sender");
  sensor::Sensor local_sensor;
  local_sensor.state = 3.0f;
  encoder.set_sensor_count(1);
  encoder.add_sensor("temp", &local_sensor);
  encoder.send_data_(true);
  ASSERT_EQ(encoder.sent_packets.size(), 1u);

  TestablePacketTransport decoder;
  decoder.init_for_test("receiver");
  sensor::Sensor remote_sensor;
  remote_sensor.state = -999.0f;
  decoder.add_remote_sensor("sender", "temp", &remote_sensor);
  decoder.mark_failed();
  const auto &packet = encoder.sent_packets[0];
  decoder.process_({packet.data(), packet.size()});
  EXPECT_FLOAT_EQ(remote_sensor.state, -999.0f);
}

}  // namespace esphome::packet_transport::testing
