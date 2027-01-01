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
  for (uint16_t handle : {uint16_t{0x0000}, uint16_t{0x0001}}) {
    SCOPED_TRACE(handle);
    auto ev = event(0x3E, handle);
    Links links{{handle}};
    run(ev, links);
    EXPECT_EQ(handle_of(ev), NO_LINK_HANDLE);
    EXPECT_EQ(ev[0], 0x3E);
    EXPECT_EQ(ev[3], 0x00);
  }
}

TEST(BluedroidConnFailHandle, FailedEventWithoutLiveHandleIsUnchanged) {
  auto ev = event(0x3E, 0x0000);
  Links links{{0x0001}};
  run(ev, links);
  EXPECT_EQ(handle_of(ev), 0x0000);
}

TEST(BluedroidConnFailHandle, CancelledEventIsClearedWithoutLookup) {
  for (uint16_t handle : {uint16_t{0x0000}, uint16_t{0x0001}, uint16_t{0xFFFF}}) {
    SCOPED_TRACE(handle);
    auto ev = event(CONNECT_CANCELLED_STATUS, handle);
    Links links{{}};
    run(ev, links);
    EXPECT_EQ(handle_of(ev), NO_LINK_HANDLE);
    EXPECT_EQ(ev[0], CONNECT_CANCELLED_STATUS);
    EXPECT_TRUE(links.looked_up.empty());
  }
}

struct UnchangedCase {
  const char *name;
  uint8_t status;
  uint16_t handle;
  uint16_t len;
};

// Events left alone without a lookup, though a link holds the handle
TEST(BluedroidConnFailHandle, EventIsUnchangedWithoutLookup) {
  static constexpr UnchangedCase CASES[] = {
      {"successful event", 0x00, 0x0001, 18},
      // A pending link holds 0xFFFF; Bluedroid must still find it and clean it up
      {"pending link handle", 0x3E, 0xFFFF, 18},
      {"handle above connection range", 0x3E, MAX_CONNECTION_HANDLE + 1, 18},
      {"short event", CONNECT_CANCELLED_STATUS, 0x0001, 2},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    auto ev = event(c.status, c.handle);
    Links links{{c.handle}};
    run(ev, links, c.len);
    EXPECT_EQ(handle_of(ev), c.handle);
    EXPECT_TRUE(links.looked_up.empty());
  }
}

TEST(BluedroidConnFailHandle, LooksUpOnlyTheEventHandle) {
  auto ev = event(0x3E, 0x0042);
  Links links{{}};
  run(ev, links);
  ASSERT_EQ(links.looked_up.size(), 1u);
  EXPECT_EQ(links.looked_up[0], 0x0042);
}

}  // namespace esphome::esp32_ble::testing
