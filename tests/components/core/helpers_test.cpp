#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <thread>
#include "esphome/core/helpers.h"

namespace esphome {

TEST(HelpersTest, Ilog10PowersOfTen) {
  EXPECT_EQ(ilog10(1.0f), 0);
  EXPECT_EQ(ilog10(10.0f), 1);
  EXPECT_EQ(ilog10(100.0f), 2);
  EXPECT_EQ(ilog10(1000.0f), 3);
  EXPECT_EQ(ilog10(10000.0f), 4);
  EXPECT_EQ(ilog10(100000.0f), 5);
  EXPECT_EQ(ilog10(0.1f), -1);
  EXPECT_EQ(ilog10(0.001f), -3);
}

TEST(HelpersTest, Ilog10General) {
  EXPECT_EQ(ilog10(5.0f), 0);
  EXPECT_EQ(ilog10(9.99f), 0);
  EXPECT_EQ(ilog10(50.0f), 1);
  EXPECT_EQ(ilog10(99.0f), 1);
  EXPECT_EQ(ilog10(999.0f), 2);
  EXPECT_EQ(ilog10(0.5f), -1);
  EXPECT_EQ(ilog10(0.0072f), -3);
  EXPECT_EQ(ilog10(120000.0f), 5);
  EXPECT_EQ(ilog10(123456.789f), 5);
}

TEST(HelpersTest, Ilog10Negative) {
  EXPECT_EQ(ilog10(-1.0f), 0);
  EXPECT_EQ(ilog10(-10.0f), 1);
  EXPECT_EQ(ilog10(-0.1f), -1);
  EXPECT_EQ(ilog10(-123.456f), 2);
}

// Verify that ilog10 + pow10_int produces the same rounding result as log10/pow.
// ilog10 may differ from floor(log10f()) for values not exactly representable in float
// (e.g. 0.01f is 0.00999...), but the full round-trip must match.
TEST(HelpersTest, Ilog10RoundTripMatchesLog10) {
  float values[] = {0.0072f, 0.05f,   0.1f,     0.5f,     1.0f,      3.14f,     9.99f, 10.0f, 42.0f,     100.0f,
                    1234.5f, 9999.0f, 10000.0f, 99999.0f, 120000.0f, 999999.0f, -1.0f, -0.1f, -123.456f, -10000.0f};
  for (uint8_t digits = 1; digits <= 6; digits++) {
    for (float v : values) {
      // New implementation using ilog10 + pow10_int
      float factor_new = pow10_int(digits - 1 - ilog10(v));
      float result_new = roundf(v * factor_new) / factor_new;

      // Reference using log10/pow
      double factor_ref = pow(10.0, digits - std::ceil(std::log10(std::fabs(v))));
      float result_ref = static_cast<float>(round(v * factor_ref) / factor_ref);

      EXPECT_FLOAT_EQ(result_new, result_ref) << "mismatch for value=" << v << " digits=" << (int) digits;
    }
  }
}

TEST(HelpersTest, Nibbles) {
  EXPECT_EQ(high_nibble(0xA5), 0xA);
  EXPECT_EQ(low_nibble(0xA5), 0x5);
  EXPECT_EQ(high_nibble(0x0F), 0x0);
  EXPECT_EQ(low_nibble(0xF0), 0x0);
  static_assert(high_nibble(0xFF) == 0xF && low_nibble(0xFF) == 0xF, "usable in constant expressions");
}

TEST(HelpersTest, EncodeUint12) {
  EXPECT_EQ(encode_uint12(0x12, 0x3), 0x123);
  EXPECT_EQ(encode_uint12(0xFF, 0xF), 0xFFF);
  EXPECT_EQ(encode_uint12(0x00, 0x0), 0x000);
  EXPECT_EQ(encode_uint12(0x12, 0xA3), 0x123);
  // A touch record byte packing the low nibbles of X (high) and Y (low)
  const uint8_t shared = 0x5C;
  EXPECT_EQ(encode_uint12(0x34, high_nibble(shared)), 0x345);
  EXPECT_EQ(encode_uint12(0x67, low_nibble(shared)), 0x67C);
  static_assert(encode_uint12(0xAB, 0xC) == 0xABC, "usable in constant expressions");
}

TEST(HelpersTest, SignExtend) {
  EXPECT_EQ(sign_extend<24>(0x000000), 0);
  EXPECT_EQ(sign_extend<24>(0x7FFFFF), 8388607);
  EXPECT_EQ(sign_extend<24>(0x800000), -8388608);
  EXPECT_EQ(sign_extend<24>(0xFFFFFE), -2);
  EXPECT_EQ(sign_extend<24>(0xAB000001), 1);  // bits above BITS are ignored
  EXPECT_EQ(sign_extend<12>(0x7FF), 2047);
  EXPECT_EQ(sign_extend<12>(0x800), -2048);
  EXPECT_EQ(sign_extend<16>(0xFF38), -200);
  EXPECT_EQ(sign_extend<1>(1), -1);
  EXPECT_EQ(sign_extend<32>(0xFFFFFFFF), -1);
  EXPECT_EQ(sign_extend<32>(0x7FFFFFFF), INT32_MAX);
  static_assert(sign_extend<12>(0xFFF) == -1, "usable in constant expressions");
}

TEST(HelpersTest, SumBytes) {
  static constexpr uint8_t FRAME[] = {0x11, 0xDA, 0x27, 0x00, 0xC5, 0x00, 0x10};
  EXPECT_EQ(sum_bytes(FRAME, sizeof(FRAME)), 0xE7);  // the Daikin comfort frame checksum
  EXPECT_EQ(sum_bytes(FRAME, 0), 0);
  EXPECT_EQ(sum_bytes(FRAME, sizeof(FRAME), 0x19), 0x00);  // wraps at 8 bits
  static_assert(sum_bytes(FRAME, 2) == 0xEB, "usable in constant expressions");
}

TEST(HelpersTest, Sum16Bytes) {
  static constexpr uint8_t FRAME[] = {0x42, 0x4D, 0xE1, 0x00, 0x01};
  EXPECT_EQ(sum16_bytes(FRAME, sizeof(FRAME)), 0x0171);  // the PMSx003 active mode command checksum
  EXPECT_EQ(sum16_bytes(FRAME, 0), 0);
  EXPECT_EQ(sum16_bytes(FRAME, sizeof(FRAME), 0x1234), 0x13A5);
  EXPECT_EQ(sum16_bytes(FRAME, sizeof(FRAME), 0xFFFF), 0x0170);  // wraps at 16 bits
  static_assert(sum16_bytes(FRAME, 2) == 0x8F, "usable in constant expressions");
}

TEST(HelpersTest, XorBytes) {
  static constexpr uint8_t FRAME[] = {0x01, 0x03, 0x00, 0x15, 0x00};
  EXPECT_EQ(xor_bytes(FRAME + 1, 3, 0xFF), 0xE9);  // the Z-Wave GetVersion frame checksum
  EXPECT_EQ(xor_bytes(FRAME, 0), 0);
  EXPECT_EQ(xor_bytes(FRAME, 0, 0x5A), 0x5A);
  EXPECT_EQ(xor_bytes(FRAME, sizeof(FRAME)), 0x17);
  static_assert(xor_bytes(FRAME, 2) == 0x02, "usable in constant expressions");
}

TEST(HelpersTest, Crc32CheckValue) {
  static constexpr uint8_t DATA[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  EXPECT_EQ(crc32(0, DATA, sizeof(DATA)), 0xCBF43926);
}

TEST(HelpersTest, Crc32AllByteValues) {
  uint8_t data[256];
  for (size_t i = 0; i < sizeof(data); i++)
    data[i] = i;
  EXPECT_EQ(crc32(0, data, sizeof(data)), 0x29058C73);  // zlib.crc32(bytes(range(256)))
}

TEST(HelpersTest, Crc32Chained) {
  uint8_t data[256];
  for (size_t i = 0; i < sizeof(data); i++)
    data[i] = i * 7;
  const uint32_t whole = crc32(0, data, sizeof(data));
  EXPECT_EQ(crc32(crc32(0, data, 100), data + 100, sizeof(data) - 100), whole);
  EXPECT_EQ(crc32(crc32(crc32(0, data, 1), data + 1, 254), data + 255, 1), whole);
}

TEST(HelpersTest, Crc32EmptyReturnsSeed) {
  static constexpr uint8_t DATA[] = {0x00};
  EXPECT_EQ(crc32(0, DATA, 0), 0u);
  EXPECT_EQ(crc32(0x12345678, DATA, 0), 0x12345678u);
}

// Bitwise references for the table-driven CRC16 paths
static uint16_t crc16_le_bitwise(const uint8_t *data, size_t len, uint16_t crc, uint16_t poly) {
  while (len--) {
    crc ^= *data++;
    for (int i = 0; i < 8; i++)
      crc = (crc & 1) ? (crc >> 1) ^ poly : crc >> 1;
  }
  return crc;
}

static uint16_t crc16_be_bitwise(const uint8_t *data, size_t len, uint16_t crc, uint16_t poly) {
  while (len--) {
    crc ^= *data++ << 8;
    for (int i = 0; i < 8; i++)
      crc = (crc & 0x8000) ? (crc << 1) ^ poly : crc << 1;
  }
  return crc;
}

TEST(HelpersTest, Crc16CheckValues) {
  static constexpr uint8_t DATA[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  EXPECT_EQ(crc16(DATA, sizeof(DATA)), 0x4B37);                  // CRC-16/MODBUS
  EXPECT_EQ(crc16(DATA, sizeof(DATA), 0xffff, 0x8408), 0x6F91);  // CRC-16/MCRF4XX
  EXPECT_EQ(crc16be(DATA, sizeof(DATA)), 0x31C3);                // CRC-16/XMODEM
}

TEST(HelpersTest, Crc16TablesMatchBitwise) {
  uint8_t data[256];
  for (size_t i = 0; i < sizeof(data); i++)
    data[i] = i;
  // Every single byte value, then all of them in one run
  for (size_t i = 0; i <= sizeof(data); i++) {
    const uint8_t *start = i < sizeof(data) ? data + i : data;
    const uint16_t len = i < sizeof(data) ? 1 : sizeof(data);
    EXPECT_EQ(crc16(start, len, 0xffff, 0xa001), crc16_le_bitwise(start, len, 0xffff, 0xa001)) << i;
    EXPECT_EQ(crc16(start, len, 0xffff, 0x8408), crc16_le_bitwise(start, len, 0xffff, 0x8408)) << i;
    EXPECT_EQ(crc16be(start, len, 0x1d0f, 0x1021), crc16_be_bitwise(start, len, 0x1d0f, 0x1021)) << i;
  }
}

TEST(HelpersTest, Crc16TablesMatchBitwiseRefinRefout) {
  static constexpr uint8_t DATA[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  for (bool refin : {false, true}) {
    for (bool refout : {false, true}) {
      const uint16_t in = refin ? 0x1234 ^ 0xffff : 0x1234;
      const uint16_t out = refout ? 0xffff : 0;
      EXPECT_EQ(crc16(DATA, sizeof(DATA), 0x1234, 0xa001, refin, refout),
                crc16_le_bitwise(DATA, sizeof(DATA), in, 0xa001) ^ out);
      EXPECT_EQ(crc16(DATA, sizeof(DATA), 0x1234, 0x8408, refin, refout),
                crc16_le_bitwise(DATA, sizeof(DATA), in, 0x8408) ^ out);
      EXPECT_EQ(crc16be(DATA, sizeof(DATA), 0x1234, 0x1021, refin, refout),
                crc16_be_bitwise(DATA, sizeof(DATA), in, 0x1021) ^ out);
    }
  }
}

TEST(StaticVectorTest, ConvertingConstructorFromSmaller) {
  StaticVector<uint8_t, 5> small{0x03, 0x00, 0x10, 0x00, 0x01};
  StaticVector<uint8_t, 253> big = small;
  ASSERT_EQ(big.size(), small.size());
  for (size_t i = 0; i < small.size(); i++) {
    EXPECT_EQ(big[i], small[i]) << "mismatch at index " << i;
  }
}

TEST(StaticVectorTest, ConvertingConstructorPartiallyFilledAndEmpty) {
  StaticVector<uint8_t, 5> partial{0xAA, 0xBB};
  StaticVector<uint8_t, 8> from_partial = partial;
  ASSERT_EQ(from_partial.size(), 2u);
  EXPECT_EQ(from_partial[0], 0xAA);
  EXPECT_EQ(from_partial[1], 0xBB);

  StaticVector<uint8_t, 5> empty;
  StaticVector<uint8_t, 8> from_empty = empty;
  EXPECT_TRUE(from_empty.empty());
}

TEST(StaticVectorTest, ConvertingConstructorSameSize) {
  StaticVector<int, 3> src{1, 2, 3};
  StaticVector<int, 3> dst = src;
  ASSERT_EQ(dst.size(), 3u);
  EXPECT_EQ(dst[2], 3);
}

TEST(StringContainsIgnoreCaseTest, NullPointerAlwaysFalse) {
  const char *haystack = nullptr;
  const char *needle = nullptr;

  EXPECT_FALSE(str_contains_ignore_case(haystack, needle));
  EXPECT_FALSE(str_contains_ignore_case("Hello World", needle));
  EXPECT_FALSE(str_contains_ignore_case(haystack, "anything"));
}

TEST(StringContainsIgnoreCaseTest, EmptySearchMatches) {
  const char *haystack = "Hello World";

  EXPECT_TRUE(str_contains_ignore_case_fallback(haystack, ""));
}

TEST(StringContainsIgnoreCaseTest, MiscCaseMatches) {
  const char *haystack = "Hello World";

  EXPECT_TRUE(str_contains_ignore_case_fallback(haystack, "Hello"));
  EXPECT_TRUE(str_contains_ignore_case_fallback(haystack, "hello"));
  EXPECT_TRUE(str_contains_ignore_case_fallback(haystack, "HELLO"));
  EXPECT_TRUE(str_contains_ignore_case_fallback(haystack, "hELLO"));
}

TEST(StringContainsIgnoreCaseTest, MiscNotMatching) {
  const char *haystack = "Hello World";

  // Expected to match
  EXPECT_TRUE(str_contains_ignore_case_fallback(haystack, "Hell"));

  // Expected not to match
  EXPECT_FALSE(str_contains_ignore_case_fallback(haystack, "Heaven"));
  EXPECT_FALSE(str_contains_ignore_case_fallback(haystack, "Hello!"));
  EXPECT_FALSE(str_contains_ignore_case_fallback(haystack, "world!"));
}

TEST(StringContainsIgnoreCaseTest, FallbackMatchesLibc) {
  const char *haystack = "Hello World";
  for (const char *needle : {"", "Hello", "hELLO", "HELLO", "Hell", "world", "World", "Heaven", "Hello!", "d"}) {
    EXPECT_EQ(str_contains_ignore_case_fallback(haystack, needle), str_contains_ignore_case(haystack, needle))
        << "needle: " << needle;
  }
  EXPECT_EQ(str_contains_ignore_case_fallback("", ""), str_contains_ignore_case("", ""));
  EXPECT_EQ(str_contains_ignore_case_fallback("ab", "abc"), str_contains_ignore_case("ab", "abc"));
}

TEST(RateLimiterTest, FirstCallPasses) {
  RateLimiter<1000> limiter;
  EXPECT_TRUE(limiter.allow(0));
  RateLimiter<1000> later;
  EXPECT_TRUE(later.allow(123456));
}

TEST(RateLimiterTest, FirstCallBeforeWrapWaitsAtMostOneInterval) {
  RateLimiter<1000> limiter;
  EXPECT_FALSE(limiter.allow(UINT32_MAX));
  EXPECT_TRUE(limiter.allow(0));
}

TEST(RateLimiterTest, BlocksWithinInterval) {
  RateLimiter<1000> limiter;
  EXPECT_TRUE(limiter.allow(5000));
  EXPECT_FALSE(limiter.allow(5000));
  EXPECT_FALSE(limiter.allow(5999));
  EXPECT_TRUE(limiter.allow(6000));
  EXPECT_FALSE(limiter.allow(6999));
  EXPECT_TRUE(limiter.allow(8500));
  EXPECT_FALSE(limiter.allow(9499));
}

TEST(RateLimiterTest, Wraparound) {
  RateLimiter<1000> limiter;
  limiter.mark(UINT32_MAX - 499);
  EXPECT_FALSE(limiter.allow(UINT32_MAX));
  EXPECT_FALSE(limiter.allow(499));
  EXPECT_TRUE(limiter.allow(500));
  EXPECT_FALSE(limiter.allow(1499));
}

TEST(RateLimiterTest, ReadyAndMark) {
  RateLimiter<1000> limiter;
  EXPECT_TRUE(limiter.ready(100));
  // ready() alone does not start an interval
  EXPECT_TRUE(limiter.ready(100));
  limiter.mark(100);
  EXPECT_FALSE(limiter.ready(1099));
  EXPECT_TRUE(limiter.ready(1100));
}

TEST(RateLimiterTest, Reset) {
  RateLimiter<1000> limiter;
  EXPECT_TRUE(limiter.allow(5000));
  EXPECT_FALSE(limiter.allow(5001));
  limiter.reset();
  EXPECT_TRUE(limiter.allow(5002));
  EXPECT_FALSE(limiter.allow(5003));
}

TEST(RateLimiterTest, Size) { EXPECT_EQ(sizeof(RateLimiter<60000>), sizeof(uint32_t)); }

static Mutex test_pointer_lock;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

TEST(LockedSharedPointerTest, CopyAndLock) {
  auto value = std::make_shared<int>(7);
  std::weak_ptr<int> weak = value;
  EXPECT_EQ(locked_copy(test_pointer_lock, value), value);
  EXPECT_EQ(locked_lock(test_pointer_lock, weak), value);
  value.reset();
  EXPECT_EQ(locked_lock(test_pointer_lock, weak), nullptr);
}

TEST(LockedSharedPointerTest, ReplaceReleasesTheOldValueAfterTheLock) {
  struct Probe {
    explicit Probe(bool *flag) : lock_free_at_destruction(flag) {}
    bool *lock_free_at_destruction;
    ~Probe() {
      // Another thread, as try_lock() on a mutex this thread already holds is undefined
      std::thread([this] {
        *this->lock_free_at_destruction = test_pointer_lock.try_lock();
        if (*this->lock_free_at_destruction)
          test_pointer_lock.unlock();
      }).join();
    }
  };
  bool lock_free_at_destruction = false;
  auto pointer = std::make_shared<Probe>(&lock_free_at_destruction);
  std::weak_ptr<Probe> weak = pointer;
  locked_replace(test_pointer_lock, pointer, {});
  EXPECT_EQ(pointer, nullptr);
  EXPECT_TRUE(weak.expired());
  EXPECT_TRUE(lock_free_at_destruction);
}

TEST(LockedSharedPointerTest, TakeClearsAndReturnsTheValue) {
  auto first = std::make_shared<int>(1);
  auto pointer = first;
  EXPECT_EQ(locked_take(test_pointer_lock, pointer), first);
  EXPECT_EQ(pointer, nullptr);
  EXPECT_EQ(locked_take(test_pointer_lock, pointer), nullptr);
}

TEST(LockedSharedPointerTest, ReplaceWeakFromShared) {
  std::weak_ptr<int> target;
  auto value = std::make_shared<int>(3);
  locked_replace(test_pointer_lock, target, value);
  EXPECT_EQ(target.lock(), value);
}

TEST(LockedSharedPointerTest, ReplaceWhileAnotherThreadReads) {
  std::shared_ptr<int> strong = std::make_shared<int>(0);
  std::weak_ptr<int> weak = strong;
  std::atomic<bool> done{false};
  std::atomic<int> reads{0};
  std::thread reader([&] {
    while (!done.load()) {
      auto locked = locked_lock(test_pointer_lock, weak);
      auto copied = locked_copy(test_pointer_lock, strong);
      if (locked != nullptr && copied != nullptr && *locked >= 0 && *copied >= 0)
        reads.fetch_add(1);
    }
  });
  for (int i = 1; i < 20000 || (reads.load() < 100 && i < 2000000); i++) {
    // Keep the published value alive in strong, so the reader can see it
    auto value = std::make_shared<int>(i);
    locked_replace(test_pointer_lock, weak, value);
    locked_replace(test_pointer_lock, strong, value);
  }
  done = true;
  reader.join();
  EXPECT_GE(reads.load(), 100);
}

TEST(LockedSharedPointerTest, EveryHelperWaitsForTheLock) {
  auto strong = std::make_shared<int>(1);
  std::weak_ptr<int> weak = strong;
  auto wait_for = [](auto helper) {
    std::atomic<bool> started{false};
    std::atomic<bool> finished{false};
    test_pointer_lock.lock();
    std::thread caller([&] {
      started = true;
      helper();
      finished = true;
    });
    for (int i = 0; i < 1000 && !started.load(); i++)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    bool started_in_time = started.load();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    bool finished_while_held = finished.load();
    test_pointer_lock.unlock();
    caller.join();
    return started_in_time && !finished_while_held && finished.load();
  };
  EXPECT_TRUE(wait_for([&] { (void) locked_copy(test_pointer_lock, strong); }));
  EXPECT_TRUE(wait_for([&] { (void) locked_lock(test_pointer_lock, weak); }));
  EXPECT_TRUE(wait_for([&] { locked_replace(test_pointer_lock, strong, std::make_shared<int>(2)); }));
  EXPECT_TRUE(wait_for([&] { (void) locked_take(test_pointer_lock, strong); }));
}

}  // namespace esphome
