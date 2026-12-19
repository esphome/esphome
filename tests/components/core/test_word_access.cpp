#include <gtest/gtest.h>

#include <array>
#include <cstdlib>
#include <cstring>

#include "esphome/core/word_access.h"

namespace esphome::core::testing {

TEST(WordAccess, LoadStoreRoundTrip) {
  uint32_t word = 0;
  word_store(&word, 0xA1B2C3D4);
  EXPECT_EQ(word, 0xA1B2C3D4u);
  EXPECT_EQ(word_load(&word), 0xA1B2C3D4u);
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

struct TailCase {
  uintptr_t text_end;
  uintptr_t lit4_end;
  uintptr_t start;
};

class IramTailStart : public ::testing::TestWithParam<TailCase> {};

TEST_P(IramTailStart, IsTheLaterEndRoundedToAWord) {
  const auto [text_end, lit4_end, start] = GetParam();
  EXPECT_EQ(word_only_internal::iram_tail_start(text_end, lit4_end), start);
}

INSTANTIATE_TEST_SUITE_P(Ends, IramTailStart,
                         ::testing::Values(TailCase{0x40106b68, 0x40106b68, 0x40106b68},
                                           TailCase{0x40106b69, 0x40106b60, 0x40106b6c},
                                           TailCase{0x40106b60, 0x40106b6a, 0x40106b6c}));

TEST(WordOnlyBump, TakesBlocksInOrderUntilTheEnd) {
  uintptr_t next = 0x40107f00;
  constexpr uintptr_t end = 0x40108000;
  EXPECT_EQ(word_only_internal::bump(next, end, 0x80), 0x40107f00u);
  EXPECT_EQ(word_only_internal::bump(next, end, 0x80), 0x40107f80u);
  EXPECT_EQ(next, end);
  // Nothing left: the caller falls back to DRAM, and the tail stays where it was
  EXPECT_EQ(word_only_internal::bump(next, end, 4), 0u);
  EXPECT_EQ(next, end);
}

TEST(WordOnlyBump, RefusesABlockLargerThanTheRest) {
  uintptr_t next = 0x40107ff8;
  EXPECT_EQ(word_only_internal::bump(next, 0x40108000, 12), 0u);
  EXPECT_EQ(next, 0x40107ff8u);
  EXPECT_EQ(word_only_internal::bump(next, 0x40108000, 8), 0x40107ff8u);
}

TEST(WordOnlyIram, NoTailOffTheEsp8266) { EXPECT_EQ(word_only_iram_free(), 0u); }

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
