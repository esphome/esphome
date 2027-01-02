#include <gtest/gtest.h>

#include "esphome/components/ltr501/ltr_definitions_501.h"

namespace esphome::ltr501::testing {

// PART_ID register (0x86): part number in bits 7:4, revision in bits 3:0
TEST(LTR501PartId, PartNumberIsTheHighNibble) {
  PartIdRegister part_id{0};
  part_id.raw = 0x80;  // LTR-501/301/558
  EXPECT_EQ(part_id.part_number_id, 0x08);
  EXPECT_EQ(part_id.revision_id, 0x00);
  part_id.raw = 0x83;
  EXPECT_EQ(part_id.part_number_id, 0x08);
  EXPECT_EQ(part_id.revision_id, 0x03);
}

}  // namespace esphome::ltr501::testing
