#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <vector>

#include "esphome/components/esp32_ble/bluedroid_conn_fail_handle.h"

namespace esphome::esp32_ble::testing {

namespace {

// Status, handle (little-endian), then the rest of an LE Connection Complete event
std::array<uint8_t, 18> event(uint8_t status, uint16_t handle) {
  return {status, uint8_t(handle), uint8_t(handle >> 8), 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05};
}

uint16_t handle_of(const std::array<uint8_t, 18> &ev) { return uint16_t(ev[1] | (ev[2] << 8)); }

// Records each lookup and reports the given handles as held by a link
struct Links {
  std::vector<uint16_t> held;
  std::vector<uint16_t> looked_up;
  bool operator()(uint16_t handle) {
    this->looked_up.push_back(handle);
    for (uint16_t h : this->held) {
      if (h == handle)
        return true;
    }
    return false;
  }
};

void run(std::array<uint8_t, 18> &ev, Links &links, uint16_t len = 18) {
  clear_failed_connection_handle(ev.data(), len, [&links](uint16_t handle) { return links(handle); });
}

}  // namespace

TEST(BluedroidConnFailHandle, FailedEventWithLiveHandleIsCleared) {
  auto ev = event(0x02, 0x0001);
  Links links{{0x0001}};
  run(ev, links);
  EXPECT_EQ(handle_of(ev), NO_LINK_HANDLE);
  EXPECT_EQ(ev[0], 0x02);
  EXPECT_EQ(ev[3], 0x00);
}

TEST(BluedroidConnFailHandle, FailedEventWithHandleZeroIsCleared) {
  auto ev = event(0x02, 0x0000);
  Links links{{0x0000}};
  run(ev, links);
  EXPECT_EQ(handle_of(ev), NO_LINK_HANDLE);
}

TEST(BluedroidConnFailHandle, FailedEventWithoutLiveHandleIsUnchanged) {
  auto ev = event(0x02, 0x0000);
  Links links{{0x0001}};
  run(ev, links);
  EXPECT_EQ(handle_of(ev), 0x0000);
}

TEST(BluedroidConnFailHandle, SuccessfulEventIsUnchanged) {
  auto ev = event(0x00, 0x0001);
  Links links{{0x0001}};
  run(ev, links);
  EXPECT_EQ(handle_of(ev), 0x0001);
  EXPECT_TRUE(links.looked_up.empty());
}

TEST(BluedroidConnFailHandle, PendingLinkHandleIsUnchanged) {
  // A pending link holds 0xFFFF; Bluedroid must still find it and clean it up
  auto ev = event(0x3E, 0xFFFF);
  Links links{{0xFFFF}};
  run(ev, links);
  EXPECT_EQ(handle_of(ev), 0xFFFF);
  EXPECT_TRUE(links.looked_up.empty());
}

TEST(BluedroidConnFailHandle, HandleAboveConnectionRangeIsUnchanged) {
  auto ev = event(0x02, MAX_CONNECTION_HANDLE + 1);
  Links links{{MAX_CONNECTION_HANDLE + 1}};
  run(ev, links);
  EXPECT_EQ(handle_of(ev), MAX_CONNECTION_HANDLE + 1);
  EXPECT_TRUE(links.looked_up.empty());
}

TEST(BluedroidConnFailHandle, ShortEventIsUnchanged) {
  auto ev = event(0x02, 0x0001);
  Links links{{0x0001}};
  run(ev, links, 2);
  EXPECT_EQ(handle_of(ev), 0x0001);
  EXPECT_TRUE(links.looked_up.empty());
}

TEST(BluedroidConnFailHandle, LooksUpOnlyTheEventHandle) {
  auto ev = event(0x02, 0x0042);
  Links links{{}};
  run(ev, links);
  ASSERT_EQ(links.looked_up.size(), 1u);
  EXPECT_EQ(links.looked_up[0], 0x0042);
}

}  // namespace esphome::esp32_ble::testing
