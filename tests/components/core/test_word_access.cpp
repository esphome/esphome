#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <limits>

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

struct PaddingCase {
  uintptr_t addr;
  size_t padding;
};

class WordPadding : public ::testing::TestWithParam<PaddingCase> {};

TEST_P(WordPadding, ReachesTheNextWord) {
  const auto [addr, padding] = GetParam();
  EXPECT_EQ(word_only_internal::word_padding(addr), padding);
}

INSTANTIATE_TEST_SUITE_P(Addresses, WordPadding,
                         ::testing::Values(PaddingCase{0x40106b68, 0}, PaddingCase{0x40106b69, 3},
                                           PaddingCase{0x40106b6a, 2}, PaddingCase{0x40106b6b, 1}));

struct TailBytesCase {
  uintptr_t start;
  uintptr_t end;
  size_t bytes;
};

class TailBytes : public ::testing::TestWithParam<TailBytesCase> {};

TEST_P(TailBytes, IsZeroOnceTheCodeReachesTheEnd) {
  const auto [start, end, bytes] = GetParam();
  EXPECT_EQ(word_only_internal::tail_bytes(start, end), bytes);
}

INSTANTIATE_TEST_SUITE_P(Bounds, TailBytes,
                         ::testing::Values(TailBytesCase{0x40106b68, 0x40108000, 0x1498},
                                           TailBytesCase{0x40108000, 0x40108000, 0},
                                           // A testing-mode link can put the code past MMU_IRAM_SIZE
                                           TailBytesCase{0x40108100, 0x40108000, 0}));

TEST(WordOnlyBump, TakesBlocksInOrderUntilTheEnd) {
  char tail[0x100];
  char *next = tail;
  EXPECT_EQ(word_only_internal::bump(next, sizeof(tail), 0x80), tail);
  EXPECT_EQ(word_only_internal::bump(next, sizeof(tail) - 0x80, 0x80), tail + 0x80);
  // Nothing left: the caller falls back to DRAM, and the tail stays where it was
  EXPECT_EQ(word_only_internal::bump(next, 0, 4), nullptr);
  EXPECT_EQ(next, tail + sizeof(tail));
}

TEST(WordOnlyBump, RefusesABlockLargerThanTheRest) {
  char tail[8];
  char *next = tail;
  EXPECT_EQ(word_only_internal::bump(next, sizeof(tail), 12), nullptr);
  EXPECT_EQ(next, tail);
  EXPECT_EQ(word_only_internal::bump(next, sizeof(tail), 8), tail);
}

TEST(WordOnlyIram, NoTailOffTheEsp8266) { EXPECT_EQ(word_only_iram_free(), 0u); }

// Every count around the unroll by four and its remainder, then one past the buffer end that must stay untouched
class WordCopyCount : public ::testing::TestWithParam<size_t> {
 protected:
  static constexpr size_t MAX_WORDS = 21;
  static constexpr uint32_t GUARD = 0x5A5A5A5A;
  static std::array<uint32_t, MAX_WORDS + 1> source() {
    std::array<uint32_t, MAX_WORDS + 1> src{};
    for (size_t i = 0; i < src.size(); i++)
      src[i] = 0x01000000u * (i + 1) + i;
    return src;
  }
  static std::array<uint32_t, MAX_WORDS + 1> expected(size_t words) {
    std::array<uint32_t, MAX_WORDS + 1> want{};
    want.fill(GUARD);
    const auto src = source();
    std::copy_n(src.begin(), words, want.begin());
    return want;
  }
};

TEST_P(WordCopyCount, CopyOutCopiesExactlyTheCount) {
  const auto src = source();
  std::array<uint32_t, MAX_WORDS + 1> dst{};
  dst.fill(GUARD);
  word_copy_out(dst.data(), src.data(), GetParam());
  EXPECT_EQ(dst, expected(GetParam()));
}

TEST_P(WordCopyCount, CopyInCopiesExactlyTheCount) {
  const auto src = source();
  std::array<uint32_t, MAX_WORDS + 1> dst{};
  dst.fill(GUARD);
  word_copy_in(dst.data(), src.data(), GetParam());
  EXPECT_EQ(dst, expected(GetParam()));
}

INSTANTIATE_TEST_SUITE_P(Counts, WordCopyCount, ::testing::Values(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 20, 21));

class WordOnlyNoBytes : public ::testing::TestWithParam<size_t> {};

TEST_P(WordOnlyNoBytes, IsNoBlock) { EXPECT_EQ(word_only_calloc(GetParam()), nullptr); }

// Zero words, and counts whose byte size wraps (to zero, and to a short non-zero block)
INSTANTIATE_TEST_SUITE_P(Counts, WordOnlyNoBytes,
                         ::testing::Values(0, std::numeric_limits<size_t>::max() / 4 + 1,
                                           std::numeric_limits<size_t>::max() / 4 + 2));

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
