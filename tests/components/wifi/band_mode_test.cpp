#include <gtest/gtest.h>

#include "esphome/components/wifi/band_mode.h"
#include "host_hooks.h"

#ifdef USE_WIFI_BAND_MODE_SELECT

namespace esphome::wifi::testing {
namespace {

TEST(WiFiBandModeTest, ExcludesUploadsThroughoutRadioChange) {
  ota::UpdateLock upload;
  int changes = 0;
  auto change = [&]() {
    ++changes;
    EXPECT_FALSE(upload.try_acquire());
  };
  ASSERT_TRUE(try_band_change(change));
  EXPECT_EQ(changes, 1);

  ASSERT_TRUE(upload.try_acquire());
  EXPECT_FALSE(try_band_change(change));
  EXPECT_EQ(changes, 1);
  upload.release();
  EXPECT_TRUE(try_band_change(change));
  EXPECT_EQ(changes, 2);
}

TEST(WiFiBandModeTest, QueuedEventsWakeTheLoopBeforeRollback) {
  BandModeEventQueue<int, 2> queue;
  int event = 0;
  wake_request_take();  // Clear a wake left by another test.
  ASSERT_TRUE(queue.push(&event));
  EXPECT_TRUE(wake_request_take());
  EXPECT_FALSE(queue.push(&event));  // Full queue, no new work.
  EXPECT_FALSE(wake_request_take());
  EXPECT_EQ(queue.pop(), &event);
}

TEST(WiFiBandModeTest, InitialAutoCallbackCanEnableWiFi) {
  WiFiComponent *previous = global_wifi_component;
  host_hooks = HostHooks{};
  WiFiComponent wifi;
  BandModeSelect band_mode(wifi);
  wifi.add_sta(make_ap("home"));
  wifi.set_enable_on_boot(false);
  int callbacks = 0;
  band_mode.add_on_state_callback([&](size_t index) {
    ++callbacks;
    EXPECT_EQ(index, 0u);
    EXPECT_TRUE(wifi.is_disabled());
    wifi.enable();
  });

  wifi.setup();

  EXPECT_EQ(callbacks, 1);
  EXPECT_FALSE(wifi.is_disabled());
  EXPECT_EQ(host_hooks.scans, 1);
  global_wifi_component = previous;
}

}  // namespace
}  // namespace esphome::wifi::testing

#endif  // USE_WIFI_BAND_MODE_SELECT
