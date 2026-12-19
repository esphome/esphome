#include <gtest/gtest.h>

#include <array>
#include <cstdlib>
#include <cstring>

#include "esphome/core/word_access.h"

namespace esphome::core::testing {

static uint32_t s_word_data[4] ESPHOME_IRAM_WORD_DATA;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

TEST(WordAccess, LoadStoreRoundTrip) {
  uint32_t word = 0;
  word_store(&word, 0xA1B2C3D4);
  EXPECT_EQ(word, 0xA1B2C3D4u);
  EXPECT_EQ(word_load(&word), 0xA1B2C3D4u);
}

TEST(WordAccess, StaticWordDataIsAlignedAndZeroed) {
  EXPECT_EQ(reinterpret_cast<uintptr_t>(s_word_data) % 4, 0u);
  for (const uint32_t &word : s_word_data)
    EXPECT_EQ(word_load(&word), 0u);
}

TEST(WordAccess, CopyOut) {
  const std::array<uint32_t, 3> src{1, 2, 0xDEADBEEF};
  std::array<uint32_t, 3> dst{};
  word_copy_out(dst.data(), src.data(), src.size());
  EXPECT_EQ(dst, src);
}

TEST(WordAccess, CopyIn) {
  const std::array<uint32_t, 3> src{0xCAFEF00D, 7, 0};
  std::array<uint32_t, 3> dst{9, 9, 9};
  word_copy_in(dst.data(), src.data(), src.size());
  EXPECT_EQ(dst, src);
}

TEST(WordAccess, CopyInAndOutOfAnyType) {
  // Ordinary RAM of any 4-byte aligned type: a struct round-trips through a word-only buffer
  struct alignas(4) Item {
    uint8_t bytes[6];
    uint16_t half;
  };
  const Item item{{1, 2, 3, 4, 5, 6}, 0xBEEF};
  std::array<uint32_t, sizeof(Item) / 4> words{};
  word_copy_in(words.data(), &item, words.size());
  Item back{};
  word_copy_out(&back, words.data(), words.size());
  EXPECT_EQ(memcmp(&back, &item, sizeof(Item)), 0);
}

template<typename T> class WordOnlyAlloc : public ::testing::Test {};
using WordOnlyTypes = ::testing::Types<uint32_t, uint32_t *>;
TYPED_TEST_SUITE(WordOnlyAlloc, WordOnlyTypes);

TYPED_TEST(WordOnlyAlloc, ZeroesEveryElement) {
  auto *buf = word_only_alloc<TypeParam>(5);
  ASSERT_NE(buf, nullptr);
  EXPECT_EQ(reinterpret_cast<uintptr_t>(buf) % 4, 0u);
  for (size_t i = 0; i < 5; i++)
    EXPECT_EQ(buf[i], TypeParam{});
  free(buf);  // NOLINT(cppcoreguidelines-no-malloc)
}

}  // namespace esphome::core::testing
