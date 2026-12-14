#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/api/api_pb2.h"
#include "esphome/components/api/proto.h"

namespace esphome::api::testing {

// Field 6 varint, field 9 string, field 8 fixed32, field 6 varint, field 9 string, unknown field 15 varint
static const uint8_t MIXED[] = {0x30, 0x01, 0x4A, 0x01, 'a',  0x45, 0x00, 0x00, 0x80,
                                0x3F, 0x30, 0x00, 0x4A, 0x02, 'b',  'c',  0x78, 0x05};

TEST(ProtoRepeatedFieldCount, CountsEveryFieldInOnePass) {
  const uint8_t field_ids[] = {6, 7, 8, 9};
  uint32_t counts[4] = {99, 99, 99, 99};
  ProtoDecodableMessage::count_repeated_fields(MIXED, sizeof(MIXED), field_ids, counts, 4);
  EXPECT_EQ(counts[0], 2u);
  EXPECT_EQ(counts[1], 0u);
  EXPECT_EQ(counts[2], 1u);
  EXPECT_EQ(counts[3], 2u);
}

TEST(ProtoRepeatedFieldCount, StopsAtTruncatedData) {
  // Field 9 claims 5 bytes but only 1 follows, so only the first field 6 counts
  const uint8_t truncated[] = {0x30, 0x01, 0x4A, 0x05, 'a'};
  const uint8_t field_ids[] = {6, 9};
  uint32_t counts[2];
  ProtoDecodableMessage::count_repeated_fields(truncated, sizeof(truncated), field_ids, counts, 2);
  EXPECT_EQ(counts[0], 1u);
  EXPECT_EQ(counts[1], 0u);
}

#ifdef USE_API_USER_DEFINED_ACTIONS
TEST(ProtoRepeatedFieldCount, SizesEveryArrayOfAServiceArgument) {
  ExecuteServiceArgument arg;
  arg.decode(MIXED, sizeof(MIXED));
  ASSERT_EQ(arg.bool_array.size(), 2u);
  EXPECT_EQ(arg.bool_array.capacity(), 2u);
  EXPECT_TRUE(arg.bool_array[0]);
  EXPECT_FALSE(arg.bool_array[1]);
  EXPECT_EQ(arg.int_array.capacity(), 0u);
  ASSERT_EQ(arg.float_array.size(), 1u);
  EXPECT_EQ(arg.float_array[0], 1.0f);
  ASSERT_EQ(arg.string_array.size(), 2u);
  EXPECT_EQ(arg.string_array.capacity(), 2u);
  EXPECT_EQ(arg.string_array[0], "a");
  EXPECT_EQ(arg.string_array[1], "bc");
}

// A list of sub messages that hold lists of their own: the outer list and every inner list are sized exactly
TEST(ProtoRepeatedFieldCount, SizesNestedListsOfAServiceRequest) {
  // key, then two arguments: {bool_array: [true], string_array: ["x", "yz"]} and {int_array: [5, 6, 7]}
  static const uint8_t REQUEST[] = {0x0D, 0x01, 0x00, 0x00, 0x00,                                    //
                                    0x12, 0x09, 0x30, 0x01, 0x4A, 0x01, 'x',  0x4A, 0x02, 'y', 'z',  //
                                    0x12, 0x06, 0x38, 0x0A, 0x38, 0x0C, 0x38, 0x0E};
  ExecuteServiceRequest req;
  req.decode(REQUEST, sizeof(REQUEST));
  EXPECT_EQ(req.key, 1u);
  ASSERT_EQ(req.args.size(), 2u);
  EXPECT_EQ(req.args.capacity(), 2u);

  const auto &first = req.args[0];
  ASSERT_EQ(first.bool_array.size(), 1u);
  EXPECT_EQ(first.bool_array.capacity(), 1u);
  EXPECT_TRUE(first.bool_array[0]);
  ASSERT_EQ(first.string_array.size(), 2u);
  EXPECT_EQ(first.string_array.capacity(), 2u);
  EXPECT_EQ(first.string_array[0], "x");
  EXPECT_EQ(first.string_array[1], "yz");
  EXPECT_EQ(first.int_array.capacity(), 0u);

  const auto &second = req.args[1];
  ASSERT_EQ(second.int_array.size(), 3u);
  EXPECT_EQ(second.int_array.capacity(), 3u);
  EXPECT_EQ(second.int_array[0], 5);
  EXPECT_EQ(second.int_array[1], 6);
  EXPECT_EQ(second.int_array[2], 7);
  EXPECT_EQ(second.string_array.capacity(), 0u);
}
#endif

}  // namespace esphome::api::testing
