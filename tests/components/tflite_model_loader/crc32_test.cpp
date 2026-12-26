#ifdef USE_HOST
#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>

#ifndef USE_TFLITE_MICRO_HELPER
#define USE_TFLITE_MICRO_HELPER
#endif
// NOLINTNEXTLINE(bugprone-suspicious-include): exercise the production check on the host.
#include "esphome/components/tflite_model_loader/crc32.cpp"

namespace esphome::tflite_model_loader::testing {

// The CRC32 (IEEE 802.3) of "123456789", the standard check value that zlib.crc32() gives too.
constexpr uint8_t CHECK_DATA[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
constexpr uint32_t CHECK_CRC = 0xCBF43926;

TEST(Crc32Test, AMatchingChecksumIsAccepted) {
  EXPECT_TRUE(verify_model_crc(CHECK_DATA, sizeof(CHECK_DATA), CHECK_CRC));
}

TEST(Crc32Test, AChangedByteIsRejected) {
  uint8_t data[sizeof(CHECK_DATA)];
  memcpy(data, CHECK_DATA, sizeof(data));
  data[4] ^= 0x01;
  EXPECT_FALSE(verify_model_crc(data, sizeof(data), CHECK_CRC));
}

TEST(Crc32Test, ATruncatedModelIsRejected) {
  EXPECT_FALSE(verify_model_crc(CHECK_DATA, sizeof(CHECK_DATA) - 1, CHECK_CRC));
}

TEST(Crc32Test, AZeroExpectedChecksumIsComparedLikeAnyOther) {
  EXPECT_FALSE(verify_model_crc(CHECK_DATA, sizeof(CHECK_DATA), 0));
}

TEST(Crc32Test, NoDataIsRejected) { EXPECT_FALSE(verify_model_crc(nullptr, 0, CHECK_CRC)); }

}  // namespace esphome::tflite_model_loader::testing
#endif  // USE_HOST
