#include <gtest/gtest.h>

#include "esphome/components/ltr_als_ps/ltr_definitions.h"

namespace esphome::ltr_als_ps::testing {

// LTR-559ALS-01 datasheet, PART_ID register (0x86): part number in bits 7:4, revision in bits 3:0
TEST(LTRAlsPsPartId, PartNumberIsTheHighNibble) {
  PartIdRegister part_id{0};
  part_id.raw = 0x92;  // LTR-553/556/559/659
  EXPECT_EQ(part_id.part_number_id, 0x09);
  EXPECT_EQ(part_id.revision_id, 0x02);
  part_id.raw = 0xA0;  // LTR-303/329
  EXPECT_EQ(part_id.part_number_id, 0x0A);
  EXPECT_EQ(part_id.revision_id, 0x00);
}

}  // namespace esphome::ltr_als_ps::testing
