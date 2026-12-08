#pragma once
// Known test signal on I2S1 (master, GPIO4/5/6), looped into the I2S0 microphone through the GPIO matrix.
// Frame n (counter c = n % 65520): R = c - 32768, L = 1 kHz sine (amp 8000) + deterministic noise (+-NOISE).
// A server can check every frame bit-exactly from R alone. Also logs CPU per task, heap and loop gaps.
#include <cmath>
#include <atomic>
#include "driver/i2s_std.h"
#include "driver/gpio.h"
#include "soc/gpio_sig_map.h"
#include "esp_rom_gpio.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esphome/core/log.h"
#include "esphome/components/microphone/microphone.h"

namespace tg {
static constexpr uint32_t PERIOD = 65520;
static constexpr int NOISE = 512;
inline i2s_chan_handle_t tx;
inline int16_t sine[48];
inline int lb_port = -1;
inline std::atomic<uint32_t> mic_bytes{0};

inline uint32_t hash(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return x;
}
inline int16_t left(uint32_t c) { return (int16_t) (sine[c % 48] + (int32_t) (hash(c) % (2 * NOISE + 1)) - NOISE); }

inline void gen_task(void *) {
  static int16_t buf[2 * 240];
  uint32_t c = 0;
  for (;;) {
    for (int i = 0; i < 240; i++) {
      buf[2 * i] = left(c);
      buf[2 * i + 1] = (int16_t) ((int32_t) c - 32768);
      if (++c == PERIOD)
        c = 0;
    }
    size_t w = 0;
    if (i2s_channel_write(tx, buf, sizeof(buf), &w, portMAX_DELAY) != ESP_OK || w != sizeof(buf)) {
      ESP_LOGE("tg", "TONEGEN FAILED: i2s write %u of %u bytes", (unsigned) w, (unsigned) sizeof(buf));
      vTaskDelay(pdMS_TO_TICKS(1000));
    }
  }
}

inline void reassert() {
  if (lb_port < 0)
    return;
  const int pins[3] = {4, 5, 6};
  const uint32_t s0[3] = {I2S0I_BCK_IN_IDX, I2S0I_WS_IN_IDX, I2S0I_SD_IN_IDX};
  const uint32_t s1[3] = {I2S1I_BCK_IN_IDX, I2S1I_WS_IN_IDX, I2S1I_SD_IN_IDX};
  for (int i = 0; i < 3; i++) {
    gpio_input_enable((gpio_num_t) pins[i]);
    esp_rom_gpio_connect_in_signal(pins[i], lb_port == 0 ? s0[i] : s1[i], false);
  }
}
inline void lb_task(void *) {
  for (;;) {
    reassert();
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

inline void start(int rx_port) {
  for (int i = 0; i < 48; i++)
    sine[i] = (int16_t) lrintf(8000.0f * sinf(2.0f * (float) M_PI * i / 48.0f));
  i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(rx_port == 0 ? I2S_NUM_1 : I2S_NUM_0, I2S_ROLE_MASTER);
  // Deep DMA ring and a high-priority writer: an underrun replays old DMA buffers (auto_clear off).
  cc.dma_desc_num = 16;
  cc.dma_frame_num = 480;
  ESP_ERROR_CHECK(i2s_new_channel(&cc, &tx, nullptr));
  i2s_std_config_t sc = {
      .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(48000),
      .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
      .gpio_cfg = {.mclk = I2S_GPIO_UNUSED,
                   .bclk = GPIO_NUM_4,
                   .ws = GPIO_NUM_5,
                   .dout = GPIO_NUM_6,
                   .din = I2S_GPIO_UNUSED,
                   .invert_flags = {}},
  };
  ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx, &sc));
  ESP_ERROR_CHECK(i2s_channel_enable(tx));
  lb_port = rx_port;
  if (xTaskCreatePinnedToCore(gen_task, "tonegen", 4096, nullptr, 18, nullptr, 1) != pdPASS ||
      xTaskCreatePinnedToCore(lb_task, "tglb", 2048, nullptr, 1, nullptr, 0) != pdPASS) {
    ESP_LOGE("tg", "TONEGEN FAILED: task creation");
    return;
  }
  ESP_LOGI("tg", "tone generator on, rx port %d", rx_port);
}

// ---- stats ----
inline int64_t last_loop_us = 0, max_gap_us = 0, sum_gap_us = 0;
inline uint32_t loops = 0;
inline void loop_tick() {
  const int64_t now = esp_timer_get_time();
  if (last_loop_us) {
    const int64_t g = now - last_loop_us;
    if (g > max_gap_us)
      max_gap_us = g;
    sum_gap_us += g;
    loops++;
  }
  last_loop_us = now;
}

#if configGENERATE_RUN_TIME_STATS
static constexpr int MAXT = 40;
inline TaskStatus_t prev[MAXT];
inline int nprev = 0;
inline uint32_t prev_total = 0;
#endif

inline void stats(const char *tag) {
  const size_t fi = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  const size_t mi = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
  const size_t li = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  const size_t fp = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  static int64_t last_us = 0;
  const int64_t now = esp_timer_get_time();
  const uint32_t mb = mic_bytes.exchange(0);
  const uint32_t mic_bps = last_us && now > last_us ? (uint32_t) (mb * 1000000LL / (now - last_us)) : 0;
  last_us = now;
  ESP_LOGI(
      "tg",
      "STAT %s heap_int=%u min_int=%u largest=%u psram=%u loops=%u avg_loop_us=%lld max_loop_gap_us=%lld mic_bps=%u",
      tag, (unsigned) fi, (unsigned) mi, (unsigned) li, (unsigned) fp, (unsigned) loops, loops ? sum_gap_us / loops : 0,
      max_gap_us, (unsigned) mic_bps);
  loops = 0;
  sum_gap_us = 0;
  max_gap_us = 0;
#if configGENERATE_RUN_TIME_STATS
  TaskStatus_t cur[MAXT];
  uint32_t total = 0;
  const int n = uxTaskGetSystemState(cur, MAXT, &total);
  if (n == 0)
    ESP_LOGW("tg", "CPU skipped: more than %d tasks", MAXT);
  const uint32_t dt = total - prev_total;
  if (n && prev_total && dt) {
    char line[400];
    line[0] = 0;
    int pos = 0, cut = 0;
    for (int i = 0; i < n; i++) {
      for (int j = 0; j < nprev; j++) {
        if (prev[j].xHandle != cur[i].xHandle)
          continue;
        const uint32_t d = cur[i].ulRunTimeCounter - prev[j].ulRunTimeCounter;
        // per-core percent (total counts one core's time)
        const float pct = 100.0f * d / dt;
        if (pct >= 0.2f && pos < (int) sizeof(line) - 40) {
          pos += snprintf(line + pos, sizeof(line) - pos, " %s=%.1f", cur[i].pcTaskName, pct);
        } else if (pct >= 0.2f) {
          cut++;
        }
        break;
      }
    }
    ESP_LOGI("tg", "CPU %s%s truncated=%d", tag, line, cut);
  }
  memcpy(prev, cur, sizeof(TaskStatus_t) * n);
  nprev = n;
  prev_total = total;
#endif
}
}  // namespace tg
