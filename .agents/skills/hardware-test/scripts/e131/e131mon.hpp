#pragma once
// Pixel monitor for the e131 hardware test: reads the strip buffer once per loop and logs every change.
#include "esphome/components/light/addressable_light.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#ifdef USE_ESP32
#include <esp_heap_caps.h>
#endif
#ifdef USE_ESP8266
#include <Esp.h>
#endif

namespace e131mon {
static constexpr int N = 10;
static char last_sig[N + 1] = "----------";
static uint32_t changes = 0, loops = 0, last_sum = 0, chg_this_sec = 0, suppressed = 0;
static uint32_t cnt[6] = {0};  // R G B 0 mixed other
static const char *TAG = "mon";
static uint32_t last_raw = 0, last_raw_ms = 0;

static char cls(const esphome::Color &c) {
  if (c.r > 200 && c.g < 60 && c.b < 60)
    return 'R';
  if (c.g > 200 && c.r < 60 && c.b < 60)
    return 'G';
  if (c.b > 200 && c.r < 60 && c.g < 60)
    return 'B';
  if (c.r < 10 && c.g < 10 && c.b < 10)
    return '0';
  if (c.r > 200 && c.g > 200 && c.b < 60)
    return 'Y';
  return '?';
}

static void tick(esphome::light::AddressableLight *out) {
  char sig[N + 1];
  for (int i = 0; i < N; i++)
    sig[i] = cls((*out)[i].get());
  sig[N] = 0;
  loops++;
  bool uni = true;
  for (int i = 1; i < N; i++)
    if (sig[i] != sig[0])
      uni = false;
  int k = !uni ? 4 : sig[0] == 'R' ? 0 : sig[0] == 'G' ? 1 : sig[0] == 'B' ? 2 : sig[0] == '0' ? 3 : 5;
  cnt[k]++;
  uint32_t now = (esphome::millis) ();
  auto r0 = (*out)[0].get();
  uint32_t raw = (r0.r << 16) | (r0.g << 8) | r0.b;
  uint32_t age = now - last_raw_ms;
  if (raw != last_raw) {
    if (age > 300 && last_raw_ms != 0 && memcmp(sig, last_sig, N) == 0)
      ESP_LOGI(TAG, "GAP t=%u g=%u sig=%s", (unsigned) now, (unsigned) age, sig);
    last_raw = raw;
    last_raw_ms = now;
  }
  if (memcmp(sig, last_sig, N) != 0) {
    changes++;
    if (chg_this_sec < 150) {
      auto c0 = (*out)[0].get();
      auto c9 = (*out)[N - 1].get();
      ESP_LOGI(TAG, "CHG t=%u sig=%s age=%u p0=%u,%u,%u p9=%u,%u,%u", (unsigned) now, sig, (unsigned) age, c0.r, c0.g,
               c0.b, c9.r, c9.g, c9.b);
    } else {
      suppressed++;
    }
    chg_this_sec++;
    memcpy(last_sig, sig, N);
  }
  if (now - last_sum >= 1000) {
#ifdef USE_ESP32
    uint32_t heap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             minh = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
#else
    uint32_t heap = ESP.getFreeHeap(), minh = 0;
#endif
    ESP_LOGI(TAG, "SUM t=%u loops=%u chg=%u supp=%u R=%u G=%u B=%u Z=%u MIX=%u OTH=%u cur=%s heap=%u min=%u",
             (unsigned) now, (unsigned) loops, (unsigned) changes, (unsigned) suppressed, (unsigned) cnt[0],
             (unsigned) cnt[1], (unsigned) cnt[2], (unsigned) cnt[3], (unsigned) cnt[4], (unsigned) cnt[5], sig,
             (unsigned) heap, (unsigned) minh);
    last_sum = now;
    chg_this_sec = 0;
    loops = changes = suppressed = 0;
    for (auto &x : cnt)
      x = 0;
  }
}
}  // namespace e131mon
