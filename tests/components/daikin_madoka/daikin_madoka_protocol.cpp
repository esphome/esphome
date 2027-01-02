#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <vector>

#include "esphome/components/daikin_madoka/daikin_madoka_protocol.h"
#include "esphome/components/daikin_madoka/daikin_madoka_setpoint.h"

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

// A complete read with 16-31 °C heating and 17-32 °C cooling limits.
static std::vector<uint8_t> setpoint_reply(uint8_t mode, uint8_t gap, float heat, float cool) {
  const auto [heat_hi, heat_lo] = decode_value(static_cast<uint16_t>(heat * 128));
  const auto [cool_hi, cool_lo] = decode_value(static_cast<uint16_t>(cool * 128));
  return make_message(0x0040, {
                                  0x20, 2, cool_hi, cool_lo,                              // Cooling target
                                  0x21, 2, heat_hi, heat_lo,                              // Heating target
                                  0x30, 1, 0,       0x31,    1,    mode, 0x32, 1,   gap,  // Profile
                                  0xA2, 2, 8,       128,     0xA3, 2,    8,    0,         // Minimums
                                  0xB2, 2, 16,      0,       0xB3, 2,    15,   128,       // Maximums
                              });
}

static SetpointConfig read_profile(std::span<const uint8_t> msg) {
  float heat, cool;
  return SetpointConfig::from_reply(msg, heat, cool);
}

TEST(DaikinMadokaSetpoint, ReplacesBothReadingsTogether) {
  float heat = 19, cool = 20;
  auto msg = setpoint_reply(3, 0, 21, 22);
  EXPECT_EQ(SetpointConfig::from_reply(msg, heat, cool).profile, TargetProfile::TARGET_PROFILE_UNKNOWN);
  EXPECT_FLOAT_EQ(heat, 21);
  EXPECT_FLOAT_EQ(cool, 22);
  msg.insert(msg.end(), {0x21, 2, 12, 0});
  msg[0] = msg.size();
  EXPECT_EQ(SetpointConfig::from_reply(msg, heat, cool).profile, TargetProfile::TARGET_PROFILE_UNKNOWN);
  EXPECT_TRUE(std::isnan(heat));
  EXPECT_TRUE(std::isnan(cool));
}

TEST(DaikinMadokaSetpoint, LinkedProfilesFollowEditedBound) {
  for (uint8_t mode : {0, 1}) {
    const uint8_t gap = 1 - mode;
    const auto config = read_profile(setpoint_reply(mode, gap, 21, 21 + gap));
    for (bool heat : {false, true}) {
      auto args =
          heat ? config.encode(23, std::nullopt, 21, 21 + gap) : config.encode(std::nullopt, 23 + gap, 21, 21 + gap);
      ASSERT_TRUE(args.has_value());
      ASSERT_EQ(args->size(), 8u);
      EXPECT_EQ((*args)[0], 0x20);
      EXPECT_EQ((*args)[4], 0x21);
      EXPECT_FLOAT_EQ(decode_setpoint(as_span(*args).subspan(2)), 23 + gap);
      EXPECT_FLOAT_EQ(decode_setpoint(as_span(*args).subspan(6)), 23);
    }
    // A range editor can send the untouched end along with the changed one.
    auto low = config.encode(20, 21 + gap, 21, 21 + gap);
    auto high = config.encode(21, 25, 21, 21 + gap);
    ASSERT_TRUE(low.has_value());
    ASSERT_EQ(low->size(), 8u);
    ASSERT_TRUE(high.has_value());
    ASSERT_EQ(high->size(), 8u);
    EXPECT_FLOAT_EQ(decode_setpoint(as_span(*low).subspan(2)), 20 + gap);
    EXPECT_FLOAT_EQ(decode_setpoint(as_span(*high).subspan(6)), 25 - gap);
    EXPECT_FALSE(config.encode(18, 26, 21, 21 + gap).has_value());
    EXPECT_FALSE(config.encode(32, std::nullopt, 21, 21 + gap).has_value());
    EXPECT_FALSE(config.encode(std::nullopt, 16, 21, 21 + gap).has_value());
    EXPECT_FALSE(config.encode(20.5f, std::nullopt, 21, 21 + gap).has_value());
    EXPECT_FALSE(config.encode(std::nullopt, NAN, 21, 21 + gap).has_value());
  }
}

static void expect_encoded_size(const std::optional<QueryArgs> &args, size_t size) {
  ASSERT_TRUE(args.has_value());
  EXPECT_EQ(args->size(), size);
}

TEST(DaikinMadokaSetpoint, SameValuesCanHaveDifferentProfiles) {
  auto linked = read_profile(setpoint_reply(1, 0, 22, 22));
  auto independent = read_profile(setpoint_reply(2, 0, 22, 22));
  EXPECT_NE(linked, independent);
  expect_encoded_size(linked.encode(20, std::nullopt, 22, 22), 8);
  expect_encoded_size(independent.encode(20, std::nullopt, 22, 22), 4);
  expect_encoded_size(independent.encode(17, 24, 22, 22), 8);
  auto crossed = read_profile(setpoint_reply(2, 0, 22, 20));
  EXPECT_EQ(independent, crossed);
  auto heat = crossed.encode(23, std::nullopt, 22, 20);
  auto cool = crossed.encode(std::nullopt, 21, 22, 20);
  ASSERT_TRUE(heat.has_value());
  ASSERT_EQ(heat->size(), 4u);
  ASSERT_TRUE(cool.has_value());
  ASSERT_EQ(cool->size(), 4u);
  EXPECT_EQ((*heat)[0], 0x21);
  EXPECT_EQ((*cool)[0], 0x20);
  EXPECT_FLOAT_EQ(decode_setpoint(as_span(*heat).subspan(2)), 23);
  EXPECT_FLOAT_EQ(decode_setpoint(as_span(*cool).subspan(2)), 21);
}

TEST(DaikinMadokaSetpoint, HeatCoolChecksBothEndsEvenForSingleBoundEdits) {
  const auto config = read_profile(setpoint_reply(2, 0, 19, 20));
  EXPECT_FALSE(config.encode(25, std::nullopt, 19, 20, true).has_value());
  EXPECT_FALSE(config.encode(std::nullopt, 18, 19, 20, true).has_value());
  EXPECT_FALSE(config.encode(25, 18, 19, 20, true).has_value());
  expect_encoded_size(config.encode(20, std::nullopt, 19, 20, true), 4);
  expect_encoded_size(config.encode(std::nullopt, 25, 19, 20, true), 4);
  // Heat and Cool can still store crossed targets.
  expect_encoded_size(config.encode(25, std::nullopt, 19, 20, false), 4);
  expect_encoded_size(config.encode(std::nullopt, 18, 19, 20, false), 4);
}

TEST(DaikinMadokaSetpoint, DistinguishesUnsupportedProfilesFromMissingAndExpiredReports) {
  float heat, cool;
  const auto unsupported = SetpointConfig::from_reply(setpoint_reply(3, 0, 20, 24), heat, cool);
  EXPECT_TRUE(unsupported.is_unsupported(heat, cool));
  EXPECT_FALSE(unsupported.encode(std::nullopt, std::nullopt, heat, cool, true).has_value());
  EXPECT_FALSE(unsupported.encode(21, std::nullopt, heat, cool).has_value());
  EXPECT_FALSE(unsupported.encode(std::nullopt, 23, heat, cool).has_value());
  EXPECT_FALSE(SetpointConfig{}.is_unsupported(NAN, NAN));
  EXPECT_FALSE(SetpointConfig{}.is_unsupported(20, NAN));
  EXPECT_FALSE(read_profile(setpoint_reply(2, 0, 25, 20)).is_unsupported(25, 20));
}

TEST(DaikinMadokaSetpoint, ModeOnlyHeatCoolChecksTheEffectivePairWithoutWritingIt) {
  const auto independent = read_profile(setpoint_reply(2, 0, 25, 20));
  EXPECT_FALSE(independent.encode(std::nullopt, std::nullopt, 25, 20, true).has_value());
  EXPECT_FALSE(independent.encode(std::nullopt, std::nullopt, NAN, 20, true).has_value());
  expect_encoded_size(independent.encode(std::nullopt, std::nullopt, 19, 20, true), 0);
  expect_encoded_size(independent.encode(std::nullopt, std::nullopt, 25, 25, true), 0);
  const auto linked = read_profile(setpoint_reply(0, 1, 21, 22));
  expect_encoded_size(linked.encode(std::nullopt, std::nullopt, 21, 22, true), 0);
  EXPECT_FALSE(SetpointConfig{}.encode(std::nullopt, std::nullopt, 21, 22, true).has_value());
}

TEST(DaikinMadokaSetpoint, FractionalReadingsDoNotBlockWholeDegreeEdits) {
  float heat, cool;
  const auto config = SetpointConfig::from_reply(setpoint_reply(2, 0, 21.5f, 24.5f), heat, cool);
  ASSERT_EQ(config.profile, TargetProfile::TARGET_PROFILE_INDEPENDENT);
  EXPECT_FLOAT_EQ(heat, 21.5f);
  EXPECT_FLOAT_EQ(cool, 24.5f);
  // An echoed fraction is accepted with no write, so an accompanying mode can still start.
  const auto same_heat = config.encode(heat, std::nullopt, heat, cool);
  const auto same_cool = config.encode(std::nullopt, cool, heat, cool);
  ASSERT_TRUE(same_heat.has_value());
  ASSERT_TRUE(same_cool.has_value());
  EXPECT_TRUE(same_heat->empty());
  EXPECT_TRUE(same_cool->empty());
  for (bool echo : {false, true}) {
    const auto high = config.encode(echo ? std::optional{heat} : std::nullopt, 25, heat, cool, true);
    const auto low = config.encode(22, echo ? std::optional{cool} : std::nullopt, heat, cool, true);
    ASSERT_TRUE(high.has_value());
    ASSERT_EQ(high->size(), 4u);
    ASSERT_TRUE(low.has_value());
    ASSERT_EQ(low->size(), 4u);
    EXPECT_EQ((*high)[0], 0x20);
    EXPECT_EQ((*low)[0], 0x21);
    EXPECT_FLOAT_EQ(decode_setpoint(as_span(*high).subspan(2)), 25);
    EXPECT_FLOAT_EQ(decode_setpoint(as_span(*low).subspan(2)), 22);
  }
  EXPECT_FALSE(config.encode(22.5f, 25, heat, cool).has_value());
  EXPECT_FALSE(config.encode(22, 23.5f, heat, cool).has_value());
  EXPECT_FALSE(config.encode(22, std::nullopt, NAN, cool).has_value());
  const auto linked = read_profile(setpoint_reply(0, 1, 21.5f, 22.5f));
  const auto same_pair = linked.encode(21.5f, 22.5f, 21.5f, 22.5f);
  ASSERT_TRUE(same_pair.has_value());
  EXPECT_TRUE(same_pair->empty());
  expect_encoded_size(linked.encode(23, 22.5f, 21.5f, 22.5f), 8);
  EXPECT_EQ(read_profile(setpoint_reply(0, 1, 21.5f, 22)).profile, TargetProfile::TARGET_PROFILE_UNKNOWN);
  EXPECT_EQ(read_profile(setpoint_reply(2, 0, 31.5f, 24)).profile, TargetProfile::TARGET_PROFILE_UNKNOWN);
}

TEST(DaikinMadokaSetpoint, RepeatedBlocksMustAgree) {
  const auto reply = setpoint_reply(0, 1, 21, 22);
  const auto config = read_profile(reply);
  auto repeated = reply;
  repeated.insert(repeated.end(), reply.begin() + MESSAGE_HEADER_SIZE, reply.end());
  repeated[0] = repeated.size();
  EXPECT_EQ(read_profile(repeated), config);
  for (size_t pos = reply.size(); pos < repeated.size(); pos += 2 + repeated[pos + 1]) {
    auto conflict = repeated;
    conflict[pos + 2] ^= 1;
    EXPECT_EQ(read_profile(conflict).profile, TargetProfile::TARGET_PROFILE_UNKNOWN);
    auto malformed = repeated;
    malformed[pos + 1] = 0;
    EXPECT_EQ(read_profile(malformed).profile, TargetProfile::TARGET_PROFILE_UNKNOWN);
  }
}

TEST(DaikinMadokaSetpoint, RejectsIncompleteOrUnsupportedProfiles) {
  auto truncated = setpoint_reply(2, 0, 22, 20);
  truncated.pop_back();
  truncated[0]--;
  auto duplicate = setpoint_reply(1, 0, 22, 22);
  duplicate.insert(duplicate.end(), {0x31, 1, 2});
  duplicate[0] += 3;
  auto restricted = setpoint_reply(2, 0, 22, 20);
  restricted[14] = 1;
  for (const auto &msg : {truncated, duplicate, restricted, setpoint_reply(0, 1, 22, 22), setpoint_reply(1, 1, 21, 22),
                          setpoint_reply(2, 0, 32, 20), setpoint_reply(3, 0, 22, 20)}) {
    const auto config = read_profile(msg);
    EXPECT_EQ(config.profile, TargetProfile::TARGET_PROFILE_UNKNOWN);
    EXPECT_FALSE(config.encode(20, 23, 22, 20).has_value());
  }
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
