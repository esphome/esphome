#pragma once
// Test-only observer: reads StreamingModel's protected stream state through member pointers formed in a subclass
// (WakeWordModel is final), so no change to the component, and records the stride step sequence after enable().
#include "esphome/components/micro_wake_word/micro_wake_word.h"
#include "esphome/components/micro_wake_word/streaming_model.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include <cstdio>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace mwwpeek {
using esphome::micro_wake_word::StreamingModel;
using esphome::micro_wake_word::WakeWordModel;

struct Peek : StreamingModel {
  static uint8_t step(WakeWordModel *m) { return base(m)->*&Peek::current_stride_step_; }
  static bool unproc(WakeWordModel *m) { return base(m)->*&Peek::unprocessed_probability_status_; }
  static bool loaded(WakeWordModel *m) { return base(m)->*&Peek::loaded_; }
  static int ignore(WakeWordModel *m) { return base(m)->*&Peek::ignore_windows_; }
  static StreamingModel *base(WakeWordModel *m) { return m; }
};

static constexpr const char *TAG = "mwwpeek";
inline WakeWordModel *g_model = nullptr;
inline const char *g_label = "";
inline TaskHandle_t g_task = nullptr;
inline uint32_t g_enable_ms = 0;
inline int g_cycles = 0, g_early = 0, g_stale_pending = 0;

// Samples the model every 1 ms for 250 ms after enable(): logs the step sequence until the first prediction.
inline void monitor_task(void * /*arg*/) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    WakeWordModel *m = g_model;
    char seq[64];
    int n = 0;
    uint8_t last = Peek::step(m);
    bool was_loaded = Peek::loaded(m);
    n += snprintf(seq + n, sizeof(seq) - n, "%u", last);
    int features = 0;
    // the poller missed a step (or started after the load), so the feature count is a lower bound
    bool skipped = was_loaded;
    uint32_t load_ms = 0, pred_ms = 0;
    for (int i = 0; i < 250 && pred_ms == 0; i++) {
      vTaskDelay(1);
      bool l = Peek::loaded(m);
      if (l && !was_loaded)
        load_ms = esphome::millis();
      was_loaded = l;
      uint8_t s = Peek::step(m);
      if (s != last && l) {
        if (s != last % 3 + 1)
          skipped = true;
        features++;
        last = s;
        if (n < (int) sizeof(seq) - 4)
          n += snprintf(seq + n, sizeof(seq) - n, ",%u", s);
        if (s >= 3)
          pred_ms = esphome::millis();
      }
    }
    bool early = pred_ms != 0 && features < 3 && !skipped;
    g_cycles++;
    if (early)
      g_early++;
    const char *verdict = pred_ms == 0 ? "none" : (skipped ? "INCONCLUSIVE" : (features < 3 ? "EARLY" : "full"));
    ESP_LOGI(TAG, "REENABLE %s seq=%s features_to_first_prediction=%d %s load+%ums pred+%ums cycles=%d early=%d",
             g_label, seq, features, verdict, load_ms ? load_ms - g_enable_ms : 0, pred_ms ? pred_ms - g_enable_ms : 0,
             g_cycles, g_early);
  }
}

// Logs the state the model kept after its unload; call once it is disabled and unloaded.
inline void after_unload(WakeWordModel *m, const char *label) {
  bool pend = Peek::unproc(m);
  if (pend && !Peek::loaded(m))  // a timed-out unload still holds its warm-up scores
    g_stale_pending++;
  ESP_LOGI(TAG, "UNLOADED %s loaded=%d step=%u pending_score=%d ignore=%d stale_pending_total=%d", label,
           Peek::loaded(m), Peek::step(m), pend, Peek::ignore(m), g_stale_pending);
}

// The monitor task is never freed, so heap() creates it too: the first heap line is then a fair baseline.
inline void start_task() {
  if (g_task == nullptr)
    xTaskCreatePinnedToCore(monitor_task, "mwwpeek", 4096, nullptr, 20, &g_task, 0);
}

inline void enable(WakeWordModel *m, const char *label) {
  start_task();
  g_model = m;
  g_label = label;
  // only a real reload is sampled: an already loaded model is mid-stride and would give a false EARLY
  const bool reload = !Peek::loaded(m);
  ESP_LOGI(TAG, "ENABLE %s step_before=%u pending_before=%d reload=%d", label, Peek::step(m), Peek::unproc(m), reload);
  g_enable_ms = esphome::millis();
  m->enable();
  if (reload)
    xTaskNotifyGive(g_task);
}

inline void state(WakeWordModel *m, const char *label) {
  ESP_LOGI(TAG, "STATE %s enabled=%d loaded=%d step=%u pending=%d ignore=%d", label, m->is_enabled(), Peek::loaded(m),
           Peek::step(m), Peek::unproc(m), Peek::ignore(m));
}

inline void heap() {
  start_task();
  ESP_LOGI(TAG, "HEAP internal_free=%u internal_min=%u internal_largest=%u psram_free=%u psram_largest=%u",
           (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned) heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
           (unsigned) heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
           (unsigned) heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
           (unsigned) heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}
}  // namespace mwwpeek
