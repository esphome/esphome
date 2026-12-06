#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/core/hal.h"

namespace esphome::core::testing {

struct LoadEntry {
  uint16_t reg;
  uint8_t mask;
  float scale;
  const char *name;
};

static const LoadEntry ENTRIES[] PROGMEM = {
    {0x1234, 0xF0, 1.5f, "first"},
    {0xBEEF, 0x0F, -2.25f, "second"},
};

TEST(ProgmemLoad, CopiesWholeStruct) {
  const LoadEntry entry = progmem_load(&ENTRIES[1]);
  EXPECT_EQ(entry.reg, 0xBEEF);
  EXPECT_EQ(entry.mask, 0x0F);
  EXPECT_FLOAT_EQ(entry.scale, -2.25f);
  EXPECT_STREQ(entry.name, "second");
}

TEST(ProgmemLoad, CopiesScalarField) {
  EXPECT_FLOAT_EQ(progmem_load(&ENTRIES[0].scale), 1.5f);
  EXPECT_EQ(progmem_load(&ENTRIES[0].reg), 0x1234);
}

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
