#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <vector>

#include "esphome/components/daikin_madoka/daikin_madoka_protocol.h"

namespace esphome::daikin_madoka::testing {

// Builds a message {len, 0, cmd_hi, cmd_lo, args...} with the leading length byte filled in.
static std::vector<uint8_t> make_message(uint16_t cmd, const std::vector<uint8_t> &args) {
  std::vector<uint8_t> msg{0, 0, static_cast<uint8_t>(cmd >> 8), static_cast<uint8_t>(cmd & 0xFF)};
  msg.insert(msg.end(), args.begin(), args.end());
  msg[0] = static_cast<uint8_t>(msg.size());
  return msg;
}

// Splits a message into notifications of a chunk id byte plus up to 19 payload bytes.
static std::vector<std::vector<uint8_t>> make_chunks(const std::vector<uint8_t> &msg) {
  std::vector<std::vector<uint8_t>> chunks;
  for (size_t pos = 0, id = 0; pos < msg.size(); pos += MAX_CHUNK_SIZE - 1, id++) {
    std::vector<uint8_t> chunk{static_cast<uint8_t>(id)};
    size_t end = std::min(msg.size(), pos + MAX_CHUNK_SIZE - 1);
    chunk.insert(chunk.end(), msg.begin() + pos, msg.begin() + end);
    chunks.push_back(chunk);
  }
  return chunks;
}

// A setpoint reply padded with extra arguments, like the 44 argument replies seen from real controllers.
static std::vector<uint8_t> make_wide_setpoint_message() {
  std::vector<uint8_t> args;
  for (uint8_t id = 0x30; id < 0x30 + 42; id++) {
    args.push_back(id);
    args.push_back(1);
    args.push_back(id);
  }
  args.insert(args.end(), {0x20, 0x02, 0x0B, 0x00, 0x21, 0x02, 0x0A, 0x80});
  return make_message(0x0040, args);
}

TEST(DaikinMadokaAssembler, SingleChunkMessage) {
  MessageAssembler assembler;
  auto msg = make_message(0x0020, {0x20, 0x01, 0x01});
  auto chunks = make_chunks(msg);
  ASSERT_EQ(chunks.size(), 1u);
  EXPECT_EQ(assembler.feed(chunks[0]), ChunkResult::CHUNK_RESULT_COMPLETE);
  auto out = assembler.message();
  EXPECT_EQ(std::vector<uint8_t>(out.begin(), out.end()), msg);
}

TEST(DaikinMadokaAssembler, MultiChunkMessage) {
  MessageAssembler assembler;
  auto msg = make_wide_setpoint_message();
  auto chunks = make_chunks(msg);
  ASSERT_GT(chunks.size(), 2u);
  for (size_t i = 0; i + 1 < chunks.size(); i++) {
    EXPECT_EQ(assembler.feed(chunks[i]), ChunkResult::CHUNK_RESULT_PARTIAL) << "chunk " << i;
  }
  EXPECT_EQ(assembler.feed(chunks.back()), ChunkResult::CHUNK_RESULT_COMPLETE);
  auto out = assembler.message();
  EXPECT_EQ(std::vector<uint8_t>(out.begin(), out.end()), msg);

  // The next chunk 0 starts a fresh message
  auto next = make_message(0x0020, {0x20, 0x01, 0x00});
  EXPECT_EQ(assembler.feed(make_chunks(next)[0]), ChunkResult::CHUNK_RESULT_COMPLETE);
  out = assembler.message();
  EXPECT_EQ(std::vector<uint8_t>(out.begin(), out.end()), next);
}

// A sensor information reply of 64 bytes, which takes four chunks.
static std::vector<uint8_t> make_four_chunk_message() {
  std::vector<uint8_t> args;
  for (uint8_t id = 0x40; id < 0x40 + 20; id++) {
    args.push_back(id);
    args.push_back(1);
    args.push_back(id ^ 0x5A);
  }
  return make_message(0x0110, args);
}

static std::vector<uint8_t> to_vector(std::span<const uint8_t> data) { return {data.begin(), data.end()}; }

TEST(DaikinMadokaAssembler, SwappedChunksAssemble) {
  MessageAssembler assembler;
  auto msg = make_four_chunk_message();
  auto chunks = make_chunks(msg);
  ASSERT_EQ(chunks.size(), 4u);
  EXPECT_EQ(assembler.feed(chunks[1]), ChunkResult::CHUNK_RESULT_PARTIAL);
  EXPECT_EQ(assembler.feed(chunks[0]), ChunkResult::CHUNK_RESULT_PARTIAL);
  EXPECT_EQ(assembler.feed(chunks[2]), ChunkResult::CHUNK_RESULT_PARTIAL);
  EXPECT_EQ(assembler.feed(chunks[3]), ChunkResult::CHUNK_RESULT_COMPLETE);
  EXPECT_EQ(to_vector(assembler.message()), msg);

  // Chunk 0 last works as well
  EXPECT_EQ(assembler.feed(chunks[3]), ChunkResult::CHUNK_RESULT_PARTIAL);
  EXPECT_EQ(assembler.feed(chunks[2]), ChunkResult::CHUNK_RESULT_PARTIAL);
  EXPECT_EQ(assembler.feed(chunks[1]), ChunkResult::CHUNK_RESULT_PARTIAL);
  EXPECT_EQ(assembler.feed(chunks[0]), ChunkResult::CHUNK_RESULT_COMPLETE);
  EXPECT_EQ(to_vector(assembler.message()), msg);
}

TEST(DaikinMadokaAssembler, DuplicateAndInvalidChunkIds) {
  MessageAssembler assembler;
  auto msg = make_four_chunk_message();
  auto chunks = make_chunks(msg);
  ASSERT_EQ(chunks.size(), 4u);
  EXPECT_EQ(assembler.feed(chunks[0]), ChunkResult::CHUNK_RESULT_PARTIAL);
  EXPECT_EQ(assembler.feed(chunks[0]), ChunkResult::CHUNK_RESULT_PARTIAL);
  EXPECT_EQ(assembler.feed(chunks[2]), ChunkResult::CHUNK_RESULT_PARTIAL);
  // Ids past the last chunk a 255 byte message can need are rejected without losing the others
  const std::vector<uint8_t> past_end{MAX_CHUNKS, 0x01, 0x02};
  EXPECT_EQ(assembler.feed(past_end), ChunkResult::CHUNK_RESULT_INVALID_ID);
  const std::vector<uint8_t> garbage{0xFF, 0x01, 0x02};
  EXPECT_EQ(assembler.feed(garbage), ChunkResult::CHUNK_RESULT_INVALID_ID);
  EXPECT_EQ(assembler.feed(chunks[2]), ChunkResult::CHUNK_RESULT_PARTIAL);
  EXPECT_EQ(assembler.feed(chunks[1]), ChunkResult::CHUNK_RESULT_PARTIAL);
  EXPECT_EQ(assembler.feed(chunks[3]), ChunkResult::CHUNK_RESULT_COMPLETE);
  EXPECT_EQ(to_vector(assembler.message()), msg);
}

TEST(DaikinMadokaAssembler, ShortChunkBeforeTheLast) {
  // Chunk 0 carries only 5 bytes, so chunk 1 does not start at its slot's offset in the message
  MessageAssembler assembler;
  auto msg = make_message(0x0020, {0x20, 0x01, 0x01, 0x21, 0x01, 0x02, 0x22, 0x01, 0x03});
  std::vector<uint8_t> first{0x00};
  first.insert(first.end(), msg.begin(), msg.begin() + 5);
  std::vector<uint8_t> second{0x01};
  second.insert(second.end(), msg.begin() + 5, msg.end());
  EXPECT_EQ(assembler.feed(second), ChunkResult::CHUNK_RESULT_PARTIAL);
  EXPECT_EQ(assembler.feed(first), ChunkResult::CHUNK_RESULT_COMPLETE);
  EXPECT_EQ(to_vector(assembler.message()), msg);
}

TEST(DaikinMadokaAssembler, NewMessageReplacesUnfinishedOne) {
  MessageAssembler assembler;
  auto chunks = make_chunks(make_wide_setpoint_message());
  ASSERT_GT(chunks.size(), 2u);
  EXPECT_EQ(assembler.feed(chunks[0]), ChunkResult::CHUNK_RESULT_PARTIAL);
  EXPECT_EQ(assembler.feed(chunks[1]), ChunkResult::CHUNK_RESULT_PARTIAL);
  // A single chunk message takes over slot 0 and completes on its own
  auto msg = make_message(0x0020, {0x20, 0x01, 0x01});
  EXPECT_EQ(assembler.feed(make_chunks(msg)[0]), ChunkResult::CHUNK_RESULT_COMPLETE);
  EXPECT_EQ(to_vector(assembler.message()), msg);
  // The leftover chunks were dropped with it
  EXPECT_EQ(assembler.feed(chunks[2]), ChunkResult::CHUNK_RESULT_PARTIAL);
  EXPECT_TRUE(assembler.message().empty());
}

TEST(DaikinMadokaAssembler, ResetDropsLeftoverChunks) {
  // A 38 byte reply whose chunk 1 is a full 19 bytes, like the leftover chunk 1 of a lost reply
  std::vector<uint8_t> args;
  for (uint8_t id = 0x40; id < 0x40 + 10; id++)
    args.insert(args.end(), {id, 0x01, id});
  args.insert(args.end(), {0x50, 0x02, 0x01, 0x02});
  auto msg = make_message(0x0110, args);
  ASSERT_EQ(msg.size(), 2u * MAX_CHUNK_PAYLOAD);
  auto lost = make_chunks(make_four_chunk_message());
  auto next = make_chunks(msg);
  ASSERT_EQ(next.size(), 2u);

  // Without a reset the leftover chunk 1 completes the next reply with the wrong bytes
  MessageAssembler assembler;
  EXPECT_EQ(assembler.feed(lost[1]), ChunkResult::CHUNK_RESULT_PARTIAL);
  EXPECT_EQ(assembler.feed(next[0]), ChunkResult::CHUNK_RESULT_COMPLETE);
  EXPECT_NE(to_vector(assembler.message()), msg);

  // The reset at the start of the next poll batch drops it, so the reply waits for its own chunk 1
  EXPECT_EQ(assembler.feed(lost[1]), ChunkResult::CHUNK_RESULT_PARTIAL);
  assembler.reset();
  EXPECT_EQ(assembler.feed(next[0]), ChunkResult::CHUNK_RESULT_PARTIAL);
  EXPECT_TRUE(assembler.message().empty());
  EXPECT_EQ(assembler.feed(next[1]), ChunkResult::CHUNK_RESULT_COMPLETE);
  EXPECT_EQ(to_vector(assembler.message()), msg);
}

TEST(DaikinMadokaAssembler, RejectsShortAndOverlongChunks) {
  MessageAssembler assembler;
  const std::vector<uint8_t> id_only{0x00};
  EXPECT_EQ(assembler.feed(id_only), ChunkResult::CHUNK_RESULT_INVALID_LENGTH);
  // Length byte says 3 but the chunk carries 5 bytes
  const std::vector<uint8_t> overlong{0x00, 0x03, 0x00, 0x00, 0x20, 0x00};
  EXPECT_EQ(assembler.feed(overlong), ChunkResult::CHUNK_RESULT_TOO_LONG);
  EXPECT_TRUE(assembler.message().empty());
}

TEST(DaikinMadokaFindArg, FindsArgumentsInWideMessage) {
  auto msg = make_wide_setpoint_message();
  ASSERT_TRUE(is_valid_message(msg));
  EXPECT_EQ(message_function_id(msg), 0x0040);
  auto high = find_arg(msg, 0x20);
  ASSERT_EQ(high.size(), 2u);
  EXPECT_FLOAT_EQ(decode_setpoint(high), 22.0f);
  auto low = find_arg(msg, 0x21);
  ASSERT_EQ(low.size(), 2u);
  EXPECT_FLOAT_EQ(decode_setpoint(low), 21.0f);
  auto padding = find_arg(msg, 0x30 + 41);
  ASSERT_EQ(padding.size(), 1u);
  EXPECT_EQ(padding[0], 0x30 + 41);
  EXPECT_TRUE(find_arg(msg, 0x7F).empty());
}

TEST(DaikinMadokaFindArg, TruncatedArgumentIsNotReturned) {
  // Argument 0x21 claims 4 bytes but only 2 remain
  auto msg = make_message(0x0040, {0x20, 0x01, 0x05, 0x21, 0x04, 0x01, 0x02});
  EXPECT_EQ(find_arg(msg, 0x20).size(), 1u);
  EXPECT_TRUE(find_arg(msg, 0x21).empty());
  // A dangling id byte with no length byte is ignored
  auto dangling = make_message(0x0040, {0x20, 0x01, 0x05, 0x21});
  EXPECT_TRUE(find_arg(dangling, 0x21).empty());
}

TEST(DaikinMadokaFindArg, SkipsEmptyRecords) {
  // Argument 0x40 has no value (length 0xFF) and must not stop the search for 0x41
  auto msg = make_message(0x0110, {0x40, 0xFF, 0x41, 0x01, 0x17});
  auto value = find_arg(msg, 0x41);
  ASSERT_EQ(value.size(), 1u);
  EXPECT_EQ(value[0], 0x17);
  EXPECT_TRUE(find_arg(msg, 0x40).empty());
  // An empty record at the very end is fine too
  auto trailing = make_message(0x0110, {0x41, 0x01, 0x17, 0x40, 0xFF});
  EXPECT_EQ(find_arg(trailing, 0x41).size(), 1u);
  EXPECT_TRUE(find_arg(trailing, 0x40).empty());
  EXPECT_TRUE(find_arg(trailing, 0x42).empty());
}

TEST(DaikinMadokaFindArg, MessageValidation) {
  const std::vector<uint8_t> too_short{0x03, 0x00, 0x00};
  EXPECT_FALSE(is_valid_message(too_short));
  auto msg = make_message(0x0020, {0x20, 0x01, 0x01});
  msg[0]++;
  EXPECT_FALSE(is_valid_message(msg));
}

TEST(DaikinMadokaStatus, ActiveModeNeedsBothReplies) {
  EXPECT_EQ(mode_from_status(0, UNKNOWN_STATUS), DEVICE_MODE_OFF);
  EXPECT_EQ(mode_from_status(0, 4), DEVICE_MODE_OFF);
  EXPECT_EQ(mode_from_status(UNKNOWN_STATUS, UNKNOWN_STATUS), UNKNOWN_STATUS);
  EXPECT_EQ(mode_from_status(UNKNOWN_STATUS, 4), UNKNOWN_STATUS);
  EXPECT_EQ(mode_from_status(1, UNKNOWN_STATUS), UNKNOWN_STATUS);
  EXPECT_EQ(mode_from_status(1, DEVICE_MODE_COUNT), UNKNOWN_STATUS);
  EXPECT_EQ(mode_from_status(2, 4), UNKNOWN_STATUS);
  for (uint8_t mode = 0; mode < DEVICE_MODE_COUNT; mode++) {
    EXPECT_EQ(mode_from_status(1, mode), mode);
  }
}

TEST(DaikinMadokaFanSpeed, WaitsForModeWhenSpeedsDiffer) {
  const auto different = make_message(0x0050, {0x20, 1, 1, 0x21, 1, 5});
  EXPECT_TRUE(find_fan_speed(different, UNKNOWN_STATUS).empty());
  EXPECT_EQ(to_vector(find_fan_speed(different, 3)), std::vector<uint8_t>{1});
  EXPECT_EQ(to_vector(find_fan_speed(different, 4)), std::vector<uint8_t>{5});

  const auto shared = make_message(0x0050, {0x20, 1, 3, 0x21, 1, 3});
  EXPECT_EQ(to_vector(find_fan_speed(shared, UNKNOWN_STATUS)), std::vector<uint8_t>{3});
  const auto incomplete = make_message(0x0050, {0x20, 1, 3});
  EXPECT_TRUE(find_fan_speed(incomplete, UNKNOWN_STATUS).empty());
}

TEST(DaikinMadokaFanSpeed, KeepsLastSpeedUntilAnUnambiguousReply) {
  const auto different = make_message(0x0050, {0x20, 1, 1, 0x21, 1, 5});
  const auto invalid = make_message(0x0050, {0x20, 1, 6});
  const auto truncated = make_message(0x0050, {0x20, 2, 1});
  EXPECT_FALSE(fan_mode_from_status(different, UNKNOWN_STATUS, std::nullopt).has_value());
  const auto previous = fan_mode_from_status(different, 4, std::nullopt);
  EXPECT_EQ(previous, climate::CLIMATE_FAN_HIGH);
  EXPECT_EQ(fan_mode_from_status(different, UNKNOWN_STATUS, previous), previous);
  EXPECT_EQ(fan_mode_from_status(invalid, 3, previous), previous);
  EXPECT_EQ(fan_mode_from_status(truncated, 3, previous), previous);
  EXPECT_EQ(fan_mode_from_status(different, 3, previous), climate::CLIMATE_FAN_LOW);
}

TEST(DaikinMadokaFanSpeed, ValidatesTheWholeReplyBeforeChangingSpeed) {
  const auto previous = climate::CLIMATE_FAN_HIGH;
  const auto short_heat = make_message(0x0050, {0x20, 1, 1, 0x21, 2, 5});
  const auto dangling = make_message(0x0050, {0x21, 1, 1, 0x20});
  const auto short_extra = make_message(0x0050, {0x20, 1, 1, 0x21, 1, 1, 0x30, 1});
  const auto conflicting = make_message(0x0050, {0x20, 1, 1, 0x20, 1, 3});
  EXPECT_EQ(fan_mode_from_status(short_heat, 3, previous), previous);
  EXPECT_EQ(fan_mode_from_status(dangling, 4, previous), previous);
  EXPECT_EQ(fan_mode_from_status(short_extra, UNKNOWN_STATUS, previous), previous);
  EXPECT_EQ(fan_mode_from_status(conflicting, 3, previous), previous);
  EXPECT_FALSE(fan_mode_from_status(short_heat, 3, std::nullopt).has_value());

  // An empty record and an unrelated, complete argument are both legal.
  const auto valid = make_message(0x0050, {0x21, 0xFF, 0x20, 1, 1, 0x30, 2, 3, 4});
  EXPECT_EQ(fan_mode_from_status(valid, 3, previous), climate::CLIMATE_FAN_LOW);
}

static std::span<const uint8_t> as_span(const QueryArgs &args) { return {args.begin(), args.size()}; }

TEST(DaikinMadokaMergeArgs, ReplacesAndAppendsRecords) {
  // A call that only sets the low setpoint joins a queued high one, and a newer high replaces it
  QueryArgs args;
  append_setpoint(args, 0x20, 24.0f);
  QueryArgs low;
  append_setpoint(low, 0x21, 20.0f);
  EXPECT_TRUE(merge_args(args, as_span(low)));
  EXPECT_EQ(args.size(), 8u);
  QueryArgs high;
  append_setpoint(high, 0x20, 26.0f);
  EXPECT_TRUE(merge_args(args, as_span(high)));
  EXPECT_EQ(args.size(), 8u);
  EXPECT_FLOAT_EQ(26.0f, decode_setpoint(as_span(args).subspan(2, 2)));
  EXPECT_FLOAT_EQ(20.0f, decode_setpoint(as_span(args).subspan(6, 2)));
}

TEST(DaikinMadokaMergeArgs, LeavesArgsAloneWhenARecordDoesNotFit) {
  QueryArgs args;
  append_setpoint(args, 0x20, 24.0f);
  append_setpoint(args, 0x21, 20.0f);
  const std::array<uint8_t, 3> extra{0x22, 0x01, 0x00};
  EXPECT_FALSE(merge_args(args, extra));
  EXPECT_EQ(args.size(), 8u);
  // A record of another length for the same id is not merged either
  const std::array<uint8_t, 3> short_high{0x20, 0x01, 0x00};
  EXPECT_FALSE(merge_args(args, short_high));
  EXPECT_EQ(args[1], 2u);
}

TEST(DaikinMadokaSetpoint, RoundTrip) {
  StaticVector<uint8_t, MAX_QUERY_ARGS> args;
  append_setpoint(args, 0x20, 22.5f);
  append_setpoint(args, 0x21, 40.0f);  // clamped to MAX_TEMP
  ASSERT_EQ(args.size(), 8u);
  EXPECT_EQ(args[0], 0x20);
  EXPECT_EQ(args[1], 0x02);
  EXPECT_EQ(args[2], 0x0B);
  EXPECT_EQ(args[3], 0x40);
  EXPECT_FLOAT_EQ(decode_setpoint(std::span<const uint8_t>(args.data() + 2, 2)), 22.5f);
  EXPECT_EQ(args[4], 0x21);
  EXPECT_FLOAT_EQ(decode_setpoint(std::span<const uint8_t>(args.data() + 6, 2)), MAX_TEMP);

  StaticVector<uint8_t, MAX_QUERY_ARGS> low;
  append_setpoint(low, 0x21, 5.0f);  // clamped to MIN_TEMP
  EXPECT_FLOAT_EQ(decode_setpoint(std::span<const uint8_t>(low.data() + 2, 2)), MIN_TEMP);
}

}  // namespace esphome::daikin_madoka::testing
