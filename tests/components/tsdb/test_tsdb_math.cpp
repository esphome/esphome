#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include "esphome/components/tsdb/tsdb_math.h"

namespace esphome::tsdb::testing {

// The capacity solver shrinks the raw estimate until the real file geometry fits.
TEST(TsdbMath, CapacityForBytesStaysWithinBudget) {
  for (uint32_t columns = 1; columns <= 8; columns++) {
    for (uint32_t stride : {32u, 190u, 380u}) {
      for (uint64_t bytes : {4096ULL, 16384ULL, 65536ULL, 262144ULL, 1048576ULL}) {
        const uint32_t records = tsdbmath::capacity_for_bytes(bytes, columns, stride);
        EXPECT_LE(tsdbmath::file_bytes_for(records, columns, stride), bytes)
            << "columns=" << columns << " stride=" << stride << " bytes=" << bytes;
      }
    }
  }
}

// A larger budget can never hold fewer records.
TEST(TsdbMath, CapacityForBytesIsMonotonic) {
  uint32_t previous = 0;
  for (uint64_t bytes = 4096; bytes <= 262144; bytes += 4096) {
    const uint32_t records = tsdbmath::capacity_for_bytes(bytes, 4);
    EXPECT_GE(records, previous) << "bytes=" << bytes;
    previous = records;
  }
}

// The layout the estimator reports must match esp_tsdb's own arithmetic, worked
// out here by hand: checking the estimator against itself cannot catch a wrong
// index base or entry count.
TEST(TsdbMath, FileBytesMatchesEspTsdbLayout) {
  // esp_tsdb writes new files with the index at byte 1024 and reserves
  // records / stride + 1 entries, so 5290 records of 4 columns at stride 380
  // occupy 63 blocks of 1024 (ceil(5290 / 84) with 84 records per block) plus
  // 14 index entries: 1024 + 63 * 1024 + 14 * 8 = 65648.
  EXPECT_EQ(tsdbmath::file_bytes_for(5290, 4, 380), 65648u);
  // 65648 is over a 64KB budget, so that budget holds 5208 records instead:
  // 62 blocks (ceil(5208 / 84) = 62) and 5208 / 380 + 1 = 14 index entries.
  EXPECT_EQ(tsdbmath::capacity_for_bytes(65536, 4, 380), 5208u);
  EXPECT_EQ(tsdbmath::file_bytes_for(5208, 4, 380), 64624u);
  EXPECT_LE(tsdbmath::file_bytes_for(5208, 4, 380), 65536u);
}

// One index entry per record is 8 bytes against a 6-byte one-column record, so
// index overhead dominates. The old greedy shrink discarded every record here
// and setup failed with "max_file_size too small".
TEST(TsdbMath, CapacityForBytesWithStrideOneKeepsCapacity) {
  EXPECT_EQ(tsdbmath::capacity_for_bytes(393216, 1, 1), 27885u);
  EXPECT_LE(tsdbmath::file_bytes_for(27885, 1, 1), 393216u);
  EXPECT_GT(tsdbmath::capacity_for_bytes(393216, 2, 1), 0u);
}

TEST(TsdbMath, CapacityForBytesRejectsTooSmallBudget) {
  // Below the reserve the estimate is zero and the solver returns zero.
  EXPECT_EQ(tsdbmath::capacity_for_bytes(1024, 4), 0u);
  EXPECT_EQ(tsdbmath::capacity_for_bytes(2048, 4), 0u);
  // A zero column count or stride cannot describe a record.
  EXPECT_EQ(tsdbmath::file_bytes_for(0, 4), 0u);
  EXPECT_EQ(tsdbmath::file_bytes_for(10, 0), 0u);
  EXPECT_EQ(tsdbmath::file_bytes_for(10, 4, 0), 0u);
  EXPECT_EQ(tsdbmath::capacity_for_bytes(65536, 0), 0u);
  EXPECT_EQ(tsdbmath::capacity_for_bytes(65536, 4, 0), 0u);
}

TEST(TsdbMath, EncodeClampsAndReportsSaturation) {
  bool saturated = true;
  EXPECT_EQ(tsdbmath::encode(40000.0, 1.0, 0.0, &saturated), tsdbmath::RAW_MAX);
  EXPECT_TRUE(saturated);
  EXPECT_EQ(tsdbmath::encode(-40000.0, 1.0, 0.0, &saturated), tsdbmath::RAW_MIN);
  EXPECT_TRUE(saturated);
  // A huge scaled value can never masquerade as the unknown sentinel.
  EXPECT_EQ(tsdbmath::encode(1e30, 1.0, 0.0, &saturated), tsdbmath::RAW_MAX);
  EXPECT_NE(tsdbmath::encode(1e30, 1.0, 0.0, &saturated), tsdbmath::RAW_UNKNOWN);
}

TEST(TsdbMath, EncodeExactBoundariesAreNotSaturated) {
  bool saturated = true;
  EXPECT_EQ(tsdbmath::encode(32767.0, 1.0, 0.0, &saturated), tsdbmath::RAW_MAX);
  EXPECT_FALSE(saturated);
  EXPECT_EQ(tsdbmath::encode(-32767.0, 1.0, 0.0, &saturated), tsdbmath::RAW_MIN);
  EXPECT_FALSE(saturated);
  // -32768 would collide with the sentinel, so it is clamped to RAW_MIN instead.
  EXPECT_EQ(tsdbmath::encode(-32768.0, 1.0, 0.0, &saturated), tsdbmath::RAW_MIN);
  EXPECT_TRUE(saturated);
}

TEST(TsdbMath, EncodeUnknownInputs) {
  bool saturated = true;
  EXPECT_EQ(tsdbmath::encode(NAN, 1.0, 0.0, &saturated), tsdbmath::RAW_UNKNOWN);
  EXPECT_FALSE(saturated);
  EXPECT_EQ(tsdbmath::encode(1.0, 0.0), tsdbmath::RAW_UNKNOWN);
  EXPECT_EQ(tsdbmath::encode(INFINITY, 1.0), tsdbmath::RAW_UNKNOWN);
}

// A non-finite scale or offset would push the scaled value past both clamp
// comparisons and into an undefined int16 cast, so it is rejected as unknown.
TEST(TsdbMath, EncodeRejectsNonFiniteScaleAndOffset) {
  bool saturated = true;
  EXPECT_EQ(tsdbmath::encode(21.4, NAN, 0.0, &saturated), tsdbmath::RAW_UNKNOWN);
  EXPECT_FALSE(saturated);
  EXPECT_EQ(tsdbmath::encode(21.4, INFINITY), tsdbmath::RAW_UNKNOWN);
  EXPECT_EQ(tsdbmath::encode(21.4, 1.0, NAN), tsdbmath::RAW_UNKNOWN);
  EXPECT_EQ(tsdbmath::encode(21.4, 1.0, INFINITY), tsdbmath::RAW_UNKNOWN);
  // A finite value with a finite scale still encodes.
  EXPECT_EQ(tsdbmath::encode(21.4, 10.0), 214);
}

TEST(TsdbMath, EncodeDecodeRoundTrip) {
  for (double value : {-40.0, -1.5, 0.0, 21.4, 99.9}) {
    const int16_t raw = tsdbmath::encode(value, 10.0);
    EXPECT_NEAR(tsdbmath::decode(raw, 10.0), value, 0.05) << "value=" << value;
  }
  // Offset is applied on encode and removed on decode.
  for (double value : {-40.0, 21.4}) {
    const int16_t raw = tsdbmath::encode(value, 100.0, -40.0);
    EXPECT_NEAR(tsdbmath::decode(raw, 100.0, -40.0), value, 0.005) << "value=" << value;
  }
}

TEST(TsdbMath, DecodeUnknownAndInvalidScale) {
  EXPECT_TRUE(std::isnan(tsdbmath::decode(tsdbmath::RAW_UNKNOWN, 1.0)));
  EXPECT_TRUE(std::isnan(tsdbmath::decode(5, 0.0)));
  EXPECT_DOUBLE_EQ(tsdbmath::decode(123, 1.0), 123.0);
}

TEST(TsdbMath, StoredColumnsReadsOnlyAValidHeader) {
  uint8_t buffer[16] = {};
  buffer[0] = static_cast<uint8_t>(tsdbmath::FILE_MAGIC & 0xFF);
  buffer[1] = static_cast<uint8_t>((tsdbmath::FILE_MAGIC >> 8) & 0xFF);
  buffer[2] = static_cast<uint8_t>((tsdbmath::FILE_MAGIC >> 16) & 0xFF);
  buffer[3] = static_cast<uint8_t>((tsdbmath::FILE_MAGIC >> 24) & 0xFF);
  buffer[tsdbmath::HEADER_COLUMNS_OFFSET] = 4;
  EXPECT_EQ(tsdbmath::stored_columns(buffer, sizeof(buffer)), 4u);
  EXPECT_EQ(tsdbmath::stored_columns(nullptr, sizeof(buffer)), 0u);
  // Too short to hold the column count.
  EXPECT_EQ(tsdbmath::stored_columns(buffer, tsdbmath::HEADER_COLUMNS_OFFSET), 0u);
  // A foreign magic must never authorize deleting the file.
  buffer[0] ^= 0xFF;
  EXPECT_EQ(tsdbmath::stored_columns(buffer, sizeof(buffer)), 0u);
  buffer[0] ^= 0xFF;
  // Zero, or more columns than the engine supports.
  buffer[tsdbmath::HEADER_COLUMNS_OFFSET] = 0;
  EXPECT_EQ(tsdbmath::stored_columns(buffer, sizeof(buffer)), 0u);
  buffer[tsdbmath::HEADER_COLUMNS_OFFSET] = static_cast<uint8_t>(tsdbmath::MAX_COLUMNS + 1);
  EXPECT_EQ(tsdbmath::stored_columns(buffer, sizeof(buffer)), 0u);
}

TEST(TsdbMath, AggregateSkipsTheUnknownSentinel) {
  tsdbmath::Aggregate aggregate;
  EXPECT_TRUE(std::isnan(aggregate.average()));
  EXPECT_TRUE(std::isnan(aggregate.min()));
  EXPECT_TRUE(std::isnan(aggregate.max()));
  aggregate.add_raw(tsdbmath::RAW_UNKNOWN, 1.0);
  EXPECT_EQ(aggregate.count(), 0u);
  aggregate.add_raw(tsdbmath::encode(21.4, 10.0), 10.0);
  EXPECT_DOUBLE_EQ(aggregate.average(), 21.4);
  aggregate.add_raw(tsdbmath::RAW_UNKNOWN, 1.0);
  aggregate.add_raw(tsdbmath::encode(10.0, 10.0), 10.0);
  EXPECT_EQ(aggregate.count(), 2u);
  EXPECT_NEAR(aggregate.average(), 15.7, 1e-9);
  EXPECT_DOUBLE_EQ(aggregate.min(), 10.0);
  EXPECT_DOUBLE_EQ(aggregate.max(), 21.4);
}

// Encoded values sort backwards on a negative scale, so min and max must come from
// the decoded values rather than from the raw codes the engine compares.
TEST(TsdbMath, AggregateKeepsOrderOnANegativeScale) {
  tsdbmath::Aggregate aggregate;
  aggregate.add_raw(tsdbmath::encode(10.0, -1.0), -1.0);
  aggregate.add_raw(tsdbmath::encode(20.0, -1.0), -1.0);
  EXPECT_DOUBLE_EQ(aggregate.min(), 10.0);
  EXPECT_DOUBLE_EQ(aggregate.max(), 20.0);
  EXPECT_NEAR(aggregate.average(), 15.0, 1e-9);
}

TEST(TsdbMath, AggregateAppliesTheOffset) {
  tsdbmath::Aggregate aggregate;
  aggregate.add_raw(tsdbmath::encode(21.4, 100.0, -40.0), 100.0, -40.0);
  EXPECT_NEAR(aggregate.average(), 21.4, 1e-9);
  EXPECT_NEAR(aggregate.min(), 21.4, 1e-9);
}

TEST(TsdbMath, Crc32MatchesTheReferenceVector) {
  const uint8_t data[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  EXPECT_EQ(crc32(0, data, sizeof(data)), 0xCBF43926u);
}

namespace {

void put_u32_le(uint8_t *data, uint32_t value) {
  data[0] = static_cast<uint8_t>(value);
  data[1] = static_cast<uint8_t>(value >> 8);
  data[2] = static_cast<uint8_t>(value >> 16);
  data[3] = static_cast<uint8_t>(value >> 24);
}

void seal_slot(uint8_t *slot, size_t size) {
  put_u32_le(slot + tsdbmath::SIDECAR_CRC_OFFSET,
             crc32(0, slot + tsdbmath::SIDECAR_BODY_OFFSET, size - tsdbmath::SIDECAR_BODY_OFFSET));
}

}  // namespace

// A reopen rejects a slot whose write stopped early or whose bytes are torn, so only a
// complete slot with a matching CRC may count as durable.
TEST(TsdbMath, SidecarSlotNeedsTheWholeSlotAndItsCrc) {
  uint8_t slot[tsdbmath::SIDECAR1_BYTES] = {};
  put_u32_le(slot, tsdbmath::SIDECAR1_MAGIC);
  put_u32_le(slot + 4, 7);
  slot[tsdbmath::SIDECAR_BODY_OFFSET] = 0x42;
  seal_slot(slot, sizeof(slot));

  EXPECT_EQ(tsdbmath::sidecar_slot_seq(slot, sizeof(slot)), 7u);
  // Only the prefix reached the file.
  EXPECT_EQ(tsdbmath::sidecar_slot_seq(slot, 8), 0u);
  EXPECT_EQ(tsdbmath::sidecar_slot_seq(slot, sizeof(slot) - 1), 0u);
  // A torn body fails the CRC.
  slot[tsdbmath::SIDECAR_BODY_OFFSET] ^= 0xFF;
  EXPECT_EQ(tsdbmath::sidecar_slot_seq(slot, sizeof(slot)), 0u);
}

TEST(TsdbMath, SidecarSlotValidatesTheSecondFormat) {
  uint8_t slot[tsdbmath::SIDECAR2_BYTES] = {};
  put_u32_le(slot, tsdbmath::SIDECAR2_MAGIC);
  put_u32_le(slot + 4, 9);
  put_u32_le(slot + 12, 3);  // legacy_seq is part of the CRC
  seal_slot(slot, sizeof(slot));

  EXPECT_EQ(tsdbmath::sidecar_slot_seq(slot, sizeof(slot)), 9u);
  put_u32_le(slot, 0);
  EXPECT_EQ(tsdbmath::sidecar_slot_seq(slot, sizeof(slot)), 0u);
}

TEST(TsdbMath, DumpWindowStartKeepsTheNewestRows) {
  // rows * interval * margin back from the newest record.
  EXPECT_EQ(tsdbmath::dump_window_start(10000, 100, 10, 60), 10000u - 10u * 60u * 2u);
  // Never starts before the oldest record.
  EXPECT_EQ(tsdbmath::dump_window_start(10000, 9900, 10, 60), 9900u);
  // An empty history floors at 1.
  EXPECT_EQ(tsdbmath::dump_window_start(100, 0, 10, 60), 1u);
}

TEST(TsdbMath, DumpSkipKeepsOnlyTheNewestRows) {
  EXPECT_EQ(tsdbmath::dump_skip(500, 60), 440u);
  EXPECT_EQ(tsdbmath::dump_skip(60, 60), 0u);
  EXPECT_EQ(tsdbmath::dump_skip(10, 60), 0u);
}

TEST(TsdbMath, DumpNeedsWideningOnlyAboveTheOldestRecord) {
  // A short window above the oldest record is widened to the whole history.
  EXPECT_TRUE(tsdbmath::dump_needs_widening(10, 60, 5000, 100));
  // A short window that already starts at the oldest record is the whole history.
  EXPECT_FALSE(tsdbmath::dump_needs_widening(10, 60, 100, 100));
  // Enough records need no widening.
  EXPECT_FALSE(tsdbmath::dump_needs_widening(60, 60, 5000, 100));
}

TEST(TsdbMath, CsvFieldDecodesAndLeavesUnknownEmpty) {
  char out[tsdbmath::CSV_FIELD_SIZE + 1];
  EXPECT_EQ(tsdbmath::format_csv_field(out, sizeof(out), tsdbmath::encode(21.4, 10.0), 10.0), 5u);
  EXPECT_STREQ(out, ",21.4");
  EXPECT_EQ(tsdbmath::format_csv_field(out, sizeof(out), tsdbmath::RAW_UNKNOWN, 10.0), 1u);
  EXPECT_STREQ(out, ",");
  // A field that does not fit is not counted.
  EXPECT_EQ(tsdbmath::format_csv_field(out, 3, tsdbmath::encode(21.4, 10.0), 10.0), 0u);
}

TEST(TsdbMath, CsvFieldFitsTheExtremes) {
  char out[tsdbmath::CSV_FIELD_SIZE + 1];
  EXPECT_GT(tsdbmath::format_csv_field(out, sizeof(out), 1, -1e-300), 0u);
  EXPECT_GT(tsdbmath::format_csv_field(out, sizeof(out), -1, 1e300, 1e300), 0u);
}

TEST(TsdbMath, SidecarSlotWrapped) {
  uint8_t slot[64] = {0x31};  // not a TSH1 magic: the header starts at byte 16
  slot[16] = 21;              // total_records
  slot[20] = 10;              // max_records
  EXPECT_TRUE(tsdbmath::sidecar_slot_wrapped(slot, 0, 4));
  slot[16] = 20;
  EXPECT_FALSE(tsdbmath::sidecar_slot_wrapped(slot, 0, 4));
}

TEST(TsdbMath, ParseBoundTakesDigitsOnly) {
  EXPECT_EQ(*tsdbmath::parse_bound("0"), 0u);
  EXPECT_EQ(*tsdbmath::parse_bound("1700000000"), 1700000000u);
  EXPECT_EQ(*tsdbmath::parse_bound("4294967295"), 4294967295u);
  for (const char *text : {"", "-1", "+1", " 1", "1x", "abc", "4294967296", "1700000000000"})
    EXPECT_FALSE(tsdbmath::parse_bound(text).has_value()) << text;
}

TEST(TsdbMath, ResumeCursorSkipsTheRowsAlreadySent) {
  tsdbmath::ResumeCursor cursor;
  cursor.next = 100;
  cursor.new_query();
  EXPECT_TRUE(cursor.take(100));
  EXPECT_TRUE(cursor.take(101));
  EXPECT_TRUE(cursor.take(101));  // the chunk ends inside second 101
  cursor.new_query();
  EXPECT_FALSE(cursor.take(101));
  EXPECT_FALSE(cursor.take(101));
  EXPECT_TRUE(cursor.take(101));
  EXPECT_TRUE(cursor.take(102));
}

TEST(TsdbMath, ResumeCursorSpotsEvictionPastTheResumePoint) {
  tsdbmath::ResumeCursor cursor;
  cursor.next = 100;
  EXPECT_FALSE(cursor.overtaken(200, 5, 0));  // nothing sent yet
  cursor.new_query();
  EXPECT_FALSE(cursor.overtaken(200, 5, 5));  // nothing evicted since
  EXPECT_FALSE(cursor.overtaken(99, 6, 5));   // only rows already sent
  EXPECT_TRUE(cursor.overtaken(100, 6, 5));
}

TEST(TsdbMath, FrameChunk) {
  char buffer[32];
  const auto frame = [&buffer](const char *rows, bool last) {
    const size_t used = strlen(rows);
    memcpy(buffer + tsdbmath::CHUNK_HEAD_SIZE, rows, used);
    const tsdbmath::ChunkSpan span = tsdbmath::frame_chunk(buffer, used, last);
    return std::string(buffer + span.begin, span.end - span.begin);
  };
  EXPECT_EQ(frame("1,2\r\n", false), "0005\r\n1,2\r\n\r\n");
  EXPECT_EQ(frame("1,2\r\n", true), "0005\r\n1,2\r\n\r\n0\r\n\r\n");
  EXPECT_EQ(frame("", true), "0\r\n\r\n");
  EXPECT_EQ(frame("", false), "");
}

}  // namespace esphome::tsdb::testing
