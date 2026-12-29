#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "esphome/components/uart_ssh/authorized_keys.h"

namespace esphome::uart_ssh::testing {

// Appends blob as an SSH string: a big endian uint32 length, then the bytes.
static void append_key(std::vector<uint8_t> &keys, const std::vector<uint8_t> &blob) {
  uint32_t len = blob.size();
  keys.push_back(len >> 24);
  keys.push_back(len >> 16);
  keys.push_back(len >> 8);
  keys.push_back(len);
  keys.insert(keys.end(), blob.begin(), blob.end());
}

static const std::vector<uint8_t> KEY_A = {1, 2, 3, 4, 5};
static const std::vector<uint8_t> KEY_B = {9, 8, 7};
static const std::vector<uint8_t> KEY_C = {1, 2, 3};

static bool authorized(const std::vector<uint8_t> &keys, const std::vector<uint8_t> &blob) {
  return is_authorized_key(keys.data(), keys.size(), blob.data(), blob.size());
}

struct MatchCase {
  const char *name;
  std::vector<uint8_t> blob;
  bool expected;
};

class UartSshAuthorizedKeys : public ::testing::TestWithParam<MatchCase> {};

TEST_P(UartSshAuthorizedKeys, MatchesOnlyListedKeys) {
  std::vector<uint8_t> keys;
  append_key(keys, KEY_A);
  append_key(keys, KEY_B);
  EXPECT_EQ(authorized(keys, GetParam().blob), GetParam().expected);
}

INSTANTIATE_TEST_SUITE_P(Keys, UartSshAuthorizedKeys,
                         ::testing::Values(MatchCase{"first", KEY_A, true}, MatchCase{"last", KEY_B, true},
                                           // A prefix of a listed key is a different key.
                                           MatchCase{"prefix", KEY_C, false},
                                           MatchCase{"longer", {1, 2, 3, 4, 5, 6}, false},
                                           MatchCase{"same_length_other_bytes", {1, 2, 3, 4, 6}, false},
                                           MatchCase{"empty", {}, false}),
                         [](const ::testing::TestParamInfo<MatchCase> &info) { return info.param.name; });

TEST(UartSshAuthorizedKeysList, EmptyListMatchesNothing) {
  std::vector<uint8_t> keys;
  EXPECT_FALSE(authorized(keys, KEY_A));
}

TEST(UartSshAuthorizedKeysList, StopsAtATruncatedKey) {
  std::vector<uint8_t> keys;
  append_key(keys, KEY_A);
  append_key(keys, KEY_B);
  // Drop the last byte: KEY_B's length now runs past the end of the list.
  keys.pop_back();
  EXPECT_TRUE(authorized(keys, KEY_A));
  EXPECT_FALSE(authorized(keys, KEY_B));
  EXPECT_FALSE(authorized(keys, {9, 8}));
}

TEST(UartSshAuthorizedKeysList, IgnoresAPartialLengthPrefix) {
  std::vector<uint8_t> keys;
  append_key(keys, KEY_A);
  keys.push_back(0);
  keys.push_back(0);
  EXPECT_TRUE(authorized(keys, KEY_A));
}

}  // namespace esphome::uart_ssh::testing
