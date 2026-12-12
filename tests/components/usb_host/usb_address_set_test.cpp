#include <gtest/gtest.h>

#include "esphome/components/usb_host/usb_address_set.h"

namespace esphome::usb_host::testing {

TEST(USBAddressSet, AddIgnoresAddressZeroAndAbove127) {
  USBAddressSet set{};
  usb_address_set_add(set, 0);
  usb_address_set_add(set, 128);
  usb_address_set_add(set, 255);
  EXPECT_TRUE(usb_address_set_empty(set));
}

TEST(USBAddressSet, PopsTheLowestFirst) {
  USBAddressSet set{};
  for (uint8_t addr : {127, 64, 1, 32, 31, 63})
    usb_address_set_add(set, addr);
  for (uint8_t expected : {1, 31, 32, 63, 64, 127})
    EXPECT_EQ(usb_address_set_pop_lowest(set), expected);
  EXPECT_TRUE(usb_address_set_empty(set));
  EXPECT_EQ(usb_address_set_pop_lowest(set), 0);
}

TEST(USBAddressSet, WordBoundaries) {
  for (uint8_t addr : {1, 31, 32, 63, 64, 95, 96, 127}) {
    USBAddressSet set{};
    usb_address_set_add(set, addr);
    EXPECT_EQ(set[addr / 32], 1u << (addr % 32));
    EXPECT_EQ(usb_address_set_pop_lowest(set), addr);
    EXPECT_TRUE(usb_address_set_empty(set));
  }
}

TEST(USBAddressSet, KeepDropsAddressesNotAttached) {
  USBAddressSet pending{};
  USBAddressSet attached{};
  for (uint8_t addr : {2, 33, 100})
    usb_address_set_add(pending, addr);
  usb_address_set_add(attached, 33);
  usb_address_set_keep(pending, attached);
  EXPECT_EQ(usb_address_set_pop_lowest(pending), 33);
  EXPECT_TRUE(usb_address_set_empty(pending));
}

TEST(USBAddressSet, KeepAgainstAnEmptyListEmptiesTheSet) {
  USBAddressSet pending{};
  usb_address_set_add(pending, 5);
  usb_address_set_add(pending, 127);
  usb_address_set_keep(pending, USBAddressSet{});
  EXPECT_TRUE(usb_address_set_empty(pending));
  EXPECT_EQ(usb_address_set_pop_lowest(pending), 0);
}

}  // namespace esphome::usb_host::testing
