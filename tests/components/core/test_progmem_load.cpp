#include <gtest/gtest.h>

#include <cstdint>
#include <type_traits>

#include "esphome/core/hal.h"

namespace esphome::core::testing {

struct LoadEntry {
  uint16_t reg;
  uint8_t mask;
  float scale;
  const char *name;
};

static constexpr LoadEntry ENTRIES[] PROGMEM = {
    {0x1234, 0xF0, 1.5f, "first"},
    {0xBEEF, 0x0F, -2.25f, "second"},
};

TEST(ProgmemLoad, ReadsWholeStruct) {
  const auto &entry = progmem_load(&ENTRIES[1]);
  EXPECT_EQ(entry.reg, 0xBEEF);
  EXPECT_EQ(entry.mask, 0x0F);
  EXPECT_FLOAT_EQ(entry.scale, -2.25f);
  EXPECT_STREQ(entry.name, "second");
}

TEST(ProgmemLoad, CopiesScalarField) {
  EXPECT_FLOAT_EQ(progmem_load(&ENTRIES[0].scale), 1.5f);
  EXPECT_EQ(progmem_load(&ENTRIES[0].reg), 0x1234);
}

struct Load3 {
  uint8_t a, b, c;
};
struct Load12 {
  uint32_t a, b, c;
};
struct Load20 {
  uint32_t words[5];
};
struct __attribute__((packed)) Load4Packed {
  uint32_t a;
};

// The ESP8266 word-read gate: word-aligned, a whole number of words and at most 16 bytes
static_assert(progmem_word_readable<uint32_t>());
static_assert(progmem_word_readable<float>());
static_assert(progmem_word_readable<Load12>());
static_assert(!progmem_word_readable<uint8_t>());
static_assert(!progmem_word_readable<uint16_t>());
static_assert(!progmem_word_readable<Load3>());
static_assert(!progmem_word_readable<Load20>());
static_assert(!progmem_word_readable<Load4Packed>());

#ifndef USE_ESP8266
// PROGMEM is a no-op here, so the result is the table entry itself, not a copy
TEST(ProgmemLoad, ReferencesSourceOffEsp8266) {
  static_assert(std::is_same_v<progmem_ref_t<LoadEntry>, const LoadEntry &>);
  EXPECT_EQ(&progmem_load(&ENTRIES[1]), &ENTRIES[1]);
}
#endif

struct LoadTarget {
  int value;
  int bump() { return ++this->value; }
};

TEST(ProgmemLoad, CopiesMemberFunctionPointer) {
  static constexpr int (LoadTarget::*ACTION)() = &LoadTarget::bump;
  LoadTarget target{41};
  EXPECT_EQ((target.*progmem_load(&ACTION))(), 42);
}

}  // namespace esphome::core::testing
