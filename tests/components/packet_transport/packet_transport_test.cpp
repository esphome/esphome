#include "common.h"

namespace esphome::packet_transport::testing {

static const Key KEY_AA = make_key(0xAAAAAAAA);

// --- Configuration setter tests ---

TEST(PacketTransportTest, SetIsProvider) {
  TestablePacketTransport transport;
  transport.set_is_provider(true);
  EXPECT_TRUE(transport.is_provider_);
}

TEST(PacketTransportTest, SetEncryptionKey) {
  TestablePacketTransport transport;
  static const Key KEY = make_key(0xABABABAB);
  transport.set_encryption_key(KEY.data());
  EXPECT_EQ(transport.encryption_key_, KEY.data());
  EXPECT_TRUE(transport.is_encrypted_());
}

TEST(PacketTransportTest, NoEncryptionByDefault) {
  TestablePacketTransport transport;
  EXPECT_FALSE(transport.is_encrypted_());
}

TEST(PacketTransportTest, SetRollingCodeEnable) {
  TestablePacketTransport transport;
  transport.set_rolling_code_enable(true);
  EXPECT_TRUE(transport.rolling_code_enable_);
}

TEST(PacketTransportTest, SetPingPongEnable) {
  TestablePacketTransport transport;
  transport.set_ping_pong_enable(true);
  EXPECT_TRUE(transport.ping_pong_enable_);
}

TEST(PacketTransportTest, SetPingPongRecycleTime) {
  TestablePacketTransport transport;
  transport.set_ping_pong_recycle_time(600);
  EXPECT_EQ(transport.ping_pong_recycle_time_, 600u);
}

// --- Provider management ---

TEST(PacketTransportTest, AddProvider) {
  TestablePacketTransport transport;
  Provider *provider = transport.add_provider("host1");
  ASSERT_NE(provider, nullptr);
  EXPECT_STREQ(provider->name, "host1");
  EXPECT_EQ(provider->encryption_key, nullptr);
  EXPECT_EQ(transport.find_provider_("host1"), provider);
  EXPECT_EQ(transport.providers_.size(), 1u);
}

TEST(PacketTransportTest, AddProviderDuplicate) {
  TestablePacketTransport transport;
  Provider *first = transport.add_provider("host1");
  EXPECT_EQ(transport.add_provider("host1"), first);
  EXPECT_EQ(transport.providers_.size(), 1u);
}

TEST(PacketTransportTest, FindProviderExactNameOnly) {
  TestablePacketTransport transport;
  transport.add_provider("host1");
  transport.add_provider("host10");
  EXPECT_STREQ(transport.find_provider_("host1")->name, "host1");
  EXPECT_STREQ(transport.find_provider_("host10")->name, "host10");
  EXPECT_EQ(transport.find_provider_("host"), nullptr);
  EXPECT_EQ(transport.find_provider_("host100"), nullptr);
  EXPECT_EQ(transport.find_provider_("Host1"), nullptr);
  EXPECT_EQ(transport.find_provider_("unknown"), nullptr);
}

TEST(PacketTransportTest, SetProviderEncryption) {
  TestablePacketTransport transport;
  transport.add_provider("host1");
  static const Key KEY = make_key(0xCDCDCDCD);
  transport.set_provider_encryption("host1", KEY.data());
  EXPECT_EQ(transport.find_provider_("host1")->encryption_key, KEY.data());
}

TEST(PacketTransportTest, FullProviderStorageKeepsExistingEntries) {
  TestablePacketTransport transport;
  static const char *const NAMES[] = {"host1", "host2", "host3", "host4"};
  static_assert(std::size(NAMES) == TestablePacketTransport::STORAGE_COUNT);
  for (const char *name : NAMES)
    ASSERT_NE(transport.add_provider(name), nullptr);
  static const Key KEY = make_key(0xCDCDCDCD);
  EXPECT_EQ(transport.add_provider("host5"), nullptr);
  transport.set_provider_encryption("host5", KEY.data());
#ifdef USE_STATUS_SENSOR
  binary_sensor::BinarySensor status;
  transport.set_provider_status_sensor("host5", &status);
#endif
  ASSERT_EQ(transport.providers_.size(), std::size(NAMES));
  for (size_t i = 0; i < std::size(NAMES); i++) {
    EXPECT_STREQ(transport.providers_[i].name, NAMES[i]);
    EXPECT_EQ(transport.providers_[i].encryption_key, nullptr);
#ifdef USE_STATUS_SENSOR
    EXPECT_EQ(transport.providers_[i].status_sensor, nullptr);
#endif
  }
  EXPECT_EQ(transport.find_provider_("host5"), nullptr);
}

// --- Ping key tests ---

TEST(PacketTransportTest, PingKeyStoredWhenEncrypted) {
  TestablePacketTransport transport;
  transport.init_for_test("receiver");
  transport.set_encryption_key(KEY_AA.data());

  auto ping = build_ping_packet("requester", 0xDEADBEEF);
  transport.process_({ping.data(), ping.size()});

  ASSERT_EQ(transport.ping_keys_.size(), 1u);
  EXPECT_EQ(transport.ping_keys_["requester"], 0xDEADBEEFu);
}

TEST(PacketTransportTest, PingKeyIgnoredWhenNotEncrypted) {
  TestablePacketTransport transport;
  transport.init_for_test("receiver");
  // No encryption key — add_key_ should be a no-op

  auto ping = build_ping_packet("requester", 0xDEADBEEF);
  transport.process_({ping.data(), ping.size()});

  EXPECT_TRUE(transport.ping_keys_.empty());
}

TEST(PacketTransportTest, PingKeyUpdatedOnRepeat) {
  TestablePacketTransport transport;
  transport.init_for_test("receiver");
  transport.set_encryption_key(KEY_AA.data());

  auto ping1 = build_ping_packet("host1", 0x1111);
  transport.process_({ping1.data(), ping1.size()});
  EXPECT_EQ(transport.ping_keys_["host1"], 0x1111u);

  // Same host, new key value — should update in place
  auto ping2 = build_ping_packet("host1", 0x2222);
  transport.process_({ping2.data(), ping2.size()});
  EXPECT_EQ(transport.ping_keys_.size(), 1u);
  EXPECT_EQ(transport.ping_keys_["host1"], 0x2222u);
}

TEST(PacketTransportTest, PingKeyMaxLimit) {
  TestablePacketTransport transport;
  transport.init_for_test("receiver");
  transport.set_encryption_key(KEY_AA.data());

  // Fill to MAX_PING_KEYS (4)
  for (int i = 0; i < 4; i++) {
    char name[16];
    snprintf(name, sizeof(name), "host%d", i);
    auto ping = build_ping_packet(name, 0x1000 + i);
    transport.process_({ping.data(), ping.size()});
  }
  EXPECT_EQ(transport.ping_keys_.size(), 4u);

  // 5th key should be discarded
  auto ping = build_ping_packet("host4", 0x9999);
  transport.process_({ping.data(), ping.size()});
  EXPECT_EQ(transport.ping_keys_.size(), 4u);
  EXPECT_FALSE(transport.ping_keys_.contains("host4"));
}

// --- Process error handling ---

TEST(PacketTransportTest, ProcessShortBuffer) {
  TestablePacketTransport transport;
  transport.init_for_test("receiver");
  uint8_t buf[] = {0x53};
  // Too short for a magic number - should return safely
  transport.process_({buf, 1});
}

TEST(PacketTransportTest, ProcessBadMagic) {
  TestablePacketTransport transport;
  transport.init_for_test("receiver");
  uint8_t buf[] = {0xFF, 0xFF, 0x00, 0x00};
  // Wrong magic - should return safely
  transport.process_({buf, sizeof(buf)});
}

TEST(PacketTransportTest, ProcessOwnHostname) {
  TestablePacketTransport transport;
  transport.init_for_test("myself");
  // Build a packet from "myself" using a separate encoder
  TestablePacketTransport fake_sender;
  fake_sender.init_for_test("myself");
  fake_sender.send_data_(true);
  ASSERT_EQ(fake_sender.sent_packets.size(), 1u);

  auto &packet = fake_sender.sent_packets[0];
  // Should be silently ignored because hostname matches our own
  transport.process_({packet.data(), packet.size()});
}

TEST(PacketTransportTest, ProcessUnknownHostname) {
  TestablePacketTransport transport;
  transport.init_for_test("receiver");
  // No providers registered - "unknown" will not be found
  TestablePacketTransport sender;
  sender.init_for_test("unknown");
  sender.send_data_(true);
  ASSERT_EQ(sender.sent_packets.size(), 1u);

  auto &packet = sender.sent_packets[0];
  // Should return safely without crash
  transport.process_({packet.data(), packet.size()});
}

// --- Send disabled ---

TEST(PacketTransportTest, NoSendWhenDisabled) {
  TestablePacketTransport transport;
  transport.init_for_test("sender");
  transport.send_enabled = false;
  transport.send_data_(true);
  EXPECT_TRUE(transport.sent_packets.empty());
}

}  // namespace esphome::packet_transport::testing
