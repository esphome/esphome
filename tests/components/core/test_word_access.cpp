#include <gtest/gtest.h>

#include <array>
#include <cstdlib>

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

template<typename T> class WordOnlyAlloc : public ::testing::Test {};
using WordOnlyTypes = ::testing::Types<uint32_t, uint32_t *>;
TYPED_TEST_SUITE(WordOnlyAlloc, WordOnlyTypes);

TYPED_TEST(WordOnlyAlloc, ZeroesEveryElement) {
  auto *buf = word_only_alloc<TypeParam>(5);
  ASSERT_NE(buf, nullptr);
  EXPECT_EQ(reinterpret_cast<uintptr_t>(buf) % 4, 0u);
  for (size_t i = 0; i < 5; i++)
    EXPECT_EQ(buf[i], TypeParam{});
  EXPECT_FALSE(word_buffer_in_iram(buf));
  free(buf);  // NOLINT(cppcoreguidelines-no-malloc)
}

}  // namespace esphome::core::testing
