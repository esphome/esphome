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
#endif

}  // namespace esphome::api::testing
