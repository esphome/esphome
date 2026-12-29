#include <gtest/gtest.h>

#include <climits>
#include <cstring>
#include <string>
#include <vector>

#include "esphome/components/api/api_pb2.h"

namespace esphome::api::testing {

#ifdef HAS_PROTO_MESSAGE_DUMP

static std::string dump(const ProtoMessage &msg) {
  DumpBuffer out;
  return msg.dump_to(out);
}

// Fills the buffer so the next write starts with `free_chars` characters left before the terminator
static void fill_until(DumpBuffer &out, size_t start, size_t free_chars) {
  out.append(DumpBuffer::CAPACITY - 1 - free_chars - start, 'x');
}

static void expect_terminated(const DumpBuffer &out) {
  EXPECT_LE(out.size(), DumpBuffer::CAPACITY - 1);
  EXPECT_EQ(strlen(out.c_str()), out.size());
}

TEST(ProtoDump, FullAtLastCharacter) {
  DumpBuffer out;
  out.append(DumpBuffer::CAPACITY - 2, 'x');
  EXPECT_FALSE(out.full());
  out.append("y");
  EXPECT_TRUE(out.full());
  EXPECT_EQ(out.size(), DumpBuffer::CAPACITY - 1);
  out.append("z");
  EXPECT_EQ(out.size(), DumpBuffer::CAPACITY - 1);
  expect_terminated(out);
}

TEST(ProtoDump, Int32Fields) {
  ParsedTimezone tz;
  tz.std_offset_seconds = 0;
  tz.dst_offset_seconds = -1;
  EXPECT_NE(dump(tz).find("  std_offset_seconds: 0\n  dst_offset_seconds: -1\n"), std::string::npos);
  tz.std_offset_seconds = INT32_MIN;
  tz.dst_offset_seconds = INT32_MAX;
  EXPECT_NE(dump(tz).find("  std_offset_seconds: -2147483648\n  dst_offset_seconds: 2147483647\n"), std::string::npos);
}

TEST(ProtoDump, Uint32Max) {
  HelloResponse hello;
  hello.api_version_major = UINT32_MAX;
  hello.api_version_minor = 0;
  EXPECT_NE(dump(hello).find("  api_version_major: 4294967295\n  api_version_minor: 0\n"), std::string::npos);
}

// Offset of the hex in a SubscribeLogsResponse dump started at an empty buffer
static size_t bytes_field_start() {
  SubscribeLogsResponse msg;
  const std::string text = dump(msg);
  const size_t at = text.find("message: ");
  EXPECT_NE(at, std::string::npos);
  return at + strlen("message: ");
}

TEST(ProtoDump, BytesFieldEmpty) {
  SubscribeLogsResponse msg;
  EXPECT_NE(dump(msg).find("  message: \n }"), std::string::npos);
}

TEST(ProtoDump, BytesFieldWritesWholeBytesInPlace) {
  const uint8_t data[] = {0xAB, 0xCD, 0xEF};
  SubscribeLogsResponse msg;
  msg.set_message(data, sizeof(data));
  EXPECT_NE(dump(msg).find("  message: AB:CD:EF\n }"), std::string::npos);
}

TEST(ProtoDump, BytesFieldWithLittleRoom) {
  const uint8_t data[] = {0xAB, 0xCD, 0xEF};
  SubscribeLogsResponse msg;
  msg.set_message(data, sizeof(data));
  const size_t start = bytes_field_start();
  // Left before the terminator -> text written for the bytes
  const struct {
    size_t free_chars;
    const char *hex;
  } cases[] = {{0, ""}, {1, ""}, {2, "AB"}, {4, "AB"}, {5, "AB:CD"}};
  for (const auto &c : cases) {
    DumpBuffer out;
    fill_until(out, start, c.free_chars);
    msg.dump_to(out);
    SCOPED_TRACE(c.free_chars);
    expect_terminated(out);
    const std::string text = out.c_str();
    const std::string tail = text.substr(text.find("message: ") + strlen("message: "));
    EXPECT_EQ(tail.substr(0, strlen(c.hex)), c.hex);
    // Nothing past the bytes that fit
    EXPECT_TRUE(tail.size() == strlen(c.hex) || tail[strlen(c.hex)] == '\n');
  }
}

TEST(ProtoDump, BytesFieldLongerThanShown) {
  std::vector<uint8_t> data(300);
  for (size_t i = 0; i < data.size(); i++)
    data[i] = static_cast<uint8_t>(i);
  SubscribeLogsResponse msg;
  msg.set_message(data.data(), data.size());
  DumpBuffer out;
  msg.dump_to(out);
  expect_terminated(out);
  const std::string text = out.c_str();
  const std::string hex = text.substr(text.find("message: ") + strlen("message: "));
  // Whole bytes only: "XX" then ":XX" repeated, never a split byte
  ASSERT_GE(hex.size(), 2u);
  EXPECT_EQ((hex.size() + 1) % 3, 0u) << hex;
  EXPECT_EQ(hex.substr(0, 8), "00:01:02");
  // At most 160 bytes are shown, and the buffer limit applies first here
  EXPECT_LE((hex.size() + 1) / 3, 160u);
  EXPECT_GE(out.size(), DumpBuffer::CAPACITY - 3);
}

TEST(ProtoDump, RepeatedMessagesFillBuffer) {
  HomeassistantActionRequest req;
  req.service = ProgmemStringRef::from_lit("light.turn_on");
  req.data.init(40);
  for (int i = 0; i < 40; i++) {
    HomeassistantServiceMap entry;
    entry.key = ProgmemStringRef::from_lit("entity_id");
    entry.value = ProgmemStringRef::from_lit("light.kitchen_ceiling");
    req.data.push_back(entry);
  }
  DumpBuffer out;
  req.dump_to(out);
  EXPECT_TRUE(out.full());
  EXPECT_EQ(out.size(), DumpBuffer::CAPACITY - 1);
  EXPECT_EQ(out.pos(), strlen(out.c_str()));
  EXPECT_EQ(out.c_str()[DumpBuffer::CAPACITY - 1], '\0');
}

#endif  // HAS_PROTO_MESSAGE_DUMP

}  // namespace esphome::api::testing
