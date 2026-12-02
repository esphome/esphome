#pragma once
// usb_audio IDLE and drain kit: 1 ms speaker state monitor, played-frame counter on the USB speaker, uac_host stream op
// log (linker wraps), beep writer with end modes and a second write after a delay.
#include <atomic>
#include <cmath>
#include <cstring>
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esphome/core/log.h"
#include "esphome/components/speaker/speaker.h"
#include "esphome/components/audio/audio.h"
#include "usb/uac_host.h"

namespace ua {
static const char *const TAG = "ua";
using esphome::speaker::Speaker;

inline double now_ms() { return (double) esp_timer_get_time() / 1000.0; }

struct Peek : Speaker {
  static int state(Speaker *s) { return (int) (s->*(&Peek::state_)); }
};

template<class S> bool played_out(S *s) {
  if constexpr (requires { s->is_played_out(); }) {
    return s->is_played_out();
  } else {
    return false;
  }
}
template<class S> const char *drain_of(S *s) {
  if constexpr (requires { s->drain(); }) {
    s->drain();
    return "drain()";
  } else {
    s->finish();
    return "finish() (no drain())";
  }
}

inline const char *state_name(int s) {
  switch (s) {
    case 0:
      return "STOPPED";
    case 1:
      return "STARTING";
    case 2:
      return "RUNNING";
    case 3:
      return "STOPPING";
    case 4:
      return "IDLE";
    default:
      return "?";
  }
}

// ---- played frames reported by the USB speaker ----
inline std::atomic<uint32_t> played_frames{0};
inline std::atomic<int64_t> last_played_us{0};
inline std::atomic<uint32_t> written_frames{0};  // by the beep writer only
// A report's timestamp is when its frames finish playing, so a batch starts at ts - frames/48 kHz. A start later than
// the previous batch's end is silence between them (PGAP); a resumed stream after a long pause logs PRESUME.
inline void on_played(uint32_t frames, int64_t ts) {
  const int64_t prev = last_played_us.load();
  const int64_t start = ts - (int64_t) frames * 1000000 / 48000;
  if (prev != 0) {
    const double gap_ms = (start - prev) / 1000.0;
    if (gap_ms > 1000.0)
      ESP_LOGI("ua", "PRESUME after %.1f ms t=%.1f", gap_ms, ts / 1000.0);
    else if (gap_ms > 1.5)
      ESP_LOGI("ua", "PGAP %.1f ms before %u frames t=%.1f", gap_ms, (unsigned) frames, ts / 1000.0);
  }
  played_frames += frames;
  last_played_us = ts;
}

struct Mon {
  const char *name;
  Speaker *spk;
  int state;
  bool po;
};
inline Mon mons[8];
inline int n_mons = 0;
inline void add(const char *name, Speaker *s) {
  if (n_mons < 8)
    mons[n_mons++] = Mon{name, s, -1, false};
}

inline void mon_task(void *) {
  for (;;) {
    for (int i = 0; i < n_mons; i++) {
      Mon &m = mons[i];
      const int st = Peek::state(m.spk);
      const bool po = played_out(m.spk);
      if (st != m.state) {
        ESP_LOGI(TAG, "ST %s %s->%s t=%.1f played=%u last_play=%.1f", m.name, m.state < 0 ? "-" : state_name(m.state),
                 state_name(st), now_ms(), (unsigned) played_frames.load(), last_played_us.load() / 1000.0);
        m.state = st;
      }
      if (po != m.po) {
        ESP_LOGI(TAG, "PO %s %d t=%.1f played=%u", m.name, (int) po, now_ms(), (unsigned) played_frames.load());
        m.po = po;
      }
    }
    vTaskDelay(1);
  }
}
inline void start_monitor() { xTaskCreatePinnedToCore(mon_task, "uamon", 4096, nullptr, 3, nullptr, 0); }

// ---- beep writer ----
// tone ms at freq, 50 ms silence, 10 ms click; end mode 0 none, 1 drain, 2 finish, 3 stop. If gap_ms >= 0, after the
// end call wait gap_ms and write a second tone of ms2 at freq2 (with the same silence and click) and end with end2.
struct Beep {
  Speaker *spk;
  bool b24;
  uint32_t ms;
  float freq;
  int end_mode;
  int gap_ms;
  uint32_t ms2;
  float freq2;
  int end2;
};
inline Beep req;
inline std::atomic<bool> busy{false};

inline bool write_tone(const Beep &b, uint32_t tone_ms, float freq) {
  const uint32_t sr = 48000;
  const uint32_t tone = sr * tone_ms / 1000, gap = sr / 20, clk = sr / 100;
  const uint32_t total = tone + gap + clk;
  static uint8_t buf[480 * 6];
  const int amp = 6000;
  uint32_t n = 0;
  while (n < total) {
    uint32_t k = 0;
    size_t len = 0;
    for (; k < 480 && n + k < total; k++) {
      const uint32_t j = n + k;
      int v = 0;
      if (j < tone)
        v = (int) (amp * sinf(2.0f * (float) M_PI * freq * (float) j / (float) sr));
      else if (j >= tone + gap)
        v = (int) (20000 * sinf(2.0f * (float) M_PI * 2000.0f * (float) j / (float) sr));
      for (int ch = 0; ch < 2; ch++) {
        if (b.b24) {
          const int32_t v24 = v << 8;
          buf[len++] = v24 & 0xff;
          buf[len++] = (v24 >> 8) & 0xff;
          buf[len++] = (v24 >> 16) & 0xff;
        } else {
          buf[len++] = v & 0xff;
          buf[len++] = (v >> 8) & 0xff;
        }
      }
    }
    size_t off = 0;
    int tries = 0;
    while (off < len && tries < 400) {
      const size_t w = b.spk->play(buf + off, len - off, pdMS_TO_TICKS(25));
      if (w == 0)
        vTaskDelay(pdMS_TO_TICKS(5));
      off += w;
      tries++;
    }
    if (off < len) {
      ESP_LOGW(TAG, "BEEP write stalled at frame %u", (unsigned) n);
      return false;
    }
    n += k;
    written_frames += k;
  }
  return true;
}

inline const char *end_call(Speaker *s, int mode) {
  switch (mode) {
    case 1:
      return drain_of(s);
    case 2:
      s->finish();
      return "finish()";
    case 3:
      s->stop();
      return "stop()";
    default:
      return "none";
  }
}

inline void beep_task(void *) {
  Beep b = req;
  written_frames = 0;
  ESP_LOGI(TAG, "BEEP begin %u ms f=%.0f end=%d gap=%d t=%.1f played=%u", (unsigned) b.ms, b.freq, b.end_mode, b.gap_ms,
           now_ms(), (unsigned) played_frames.load());
  if (write_tone(b, b.ms, b.freq)) {
    ESP_LOGI(TAG, "BEEP written frames=%u t=%.1f", (unsigned) written_frames.load(), now_ms());
    double t = now_ms();  // before the call: the loop on the other core may act on it before it returns
    const char *what = end_call(b.spk, b.end_mode);
    ESP_LOGI(TAG, "BEEP end %s t=%.1f", what, t);
    if (b.gap_ms >= 0) {
      if (b.gap_ms > 0)
        vTaskDelay(pdMS_TO_TICKS(b.gap_ms));
      ESP_LOGI(TAG, "BEEP2 begin t=%.1f state=%s", now_ms(), state_name(Peek::state(b.spk)));
      if (write_tone(b, b.ms2, b.freq2)) {
        ESP_LOGI(TAG, "BEEP2 written frames=%u t=%.1f", (unsigned) written_frames.load(), now_ms());
        t = now_ms();
        what = end_call(b.spk, b.end2);
        ESP_LOGI(TAG, "BEEP2 end %s t=%.1f", what, t);
      }
    }
  }
  busy = false;
  vTaskDelete(nullptr);
}

inline void beep(Speaker *s, bool b24, uint32_t ms, float freq, int end_mode, int gap_ms, uint32_t ms2, float freq2,
                 int end2) {
  if (busy.exchange(true)) {
    ESP_LOGW(TAG, "BEEP busy");
    return;
  }
  if (s->is_stopped())
    s->set_audio_stream_info(esphome::audio::AudioStreamInfo(b24 ? 24 : 16, 2, 48000));
  req = Beep{s, b24, ms, freq, end_mode, gap_ms, ms2, freq2, end2};
  xTaskCreatePinnedToCore(beep_task, "uabeep", 4096, nullptr, 2, nullptr, 0);
}

inline void heap_line() {
  ESP_LOGI(TAG, "HEAP int free %u min %u largest %u psram free %u t=%.1f",
           (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned) heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
           (unsigned) heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
           (unsigned) heap_caps_get_free_size(MALLOC_CAP_SPIRAM), now_ms());
}

}  // namespace ua

// ---- uac_host stream ops (linker wraps), logged with time ----
extern "C" {
esp_err_t __real_uac_host_device_start(uac_host_device_handle_t h, const uac_host_stream_config_t *c);
esp_err_t __real_uac_host_device_stop(uac_host_device_handle_t h);
esp_err_t __real_uac_host_device_suspend(uac_host_device_handle_t h);
esp_err_t __real_uac_host_device_resume(uac_host_device_handle_t h);
__attribute__((weak)) esp_err_t __wrap_uac_host_device_start(uac_host_device_handle_t h,
                                                             const uac_host_stream_config_t *c) {
  esp_err_t e = __real_uac_host_device_start(h, c);
  ESP_LOGI("ua", "UAC start rc=%d t=%.1f", (int) e, ua::now_ms());
  return e;
}
__attribute__((weak)) esp_err_t __wrap_uac_host_device_stop(uac_host_device_handle_t h) {
  esp_err_t e = __real_uac_host_device_stop(h);
  ESP_LOGI("ua", "UAC stop rc=%d t=%.1f", (int) e, ua::now_ms());
  return e;
}
__attribute__((weak)) esp_err_t __wrap_uac_host_device_suspend(uac_host_device_handle_t h) {
  esp_err_t e = __real_uac_host_device_suspend(h);
  ESP_LOGI("ua", "UAC suspend rc=%d t=%.1f", (int) e, ua::now_ms());
  return e;
}
__attribute__((weak)) esp_err_t __wrap_uac_host_device_resume(uac_host_device_handle_t h) {
  esp_err_t e = __real_uac_host_device_resume(h);
  ESP_LOGI("ua", "UAC resume rc=%d t=%.1f", (int) e, ua::now_ms());
  return e;
}
}

// Silence written by anything other than the bench writers (the speaker's tail or finish padding), logged with time.
extern "C" {
esp_err_t __real_uac_host_device_write(uac_host_device_handle_t h, uint8_t *data, uint32_t size, uint32_t timeout);
__attribute__((weak)) esp_err_t __wrap_uac_host_device_write(uac_host_device_handle_t h, uint8_t *data, uint32_t size,
                                                             uint32_t timeout) {
  esp_err_t e = __real_uac_host_device_write(h, data, size, timeout);
  const char *tn = pcTaskGetName(nullptr);
  if (size > 0 && strcmp(tn, "uabeep") != 0 && strcmp(tn, "resampler") != 0 && strcmp(tn, "mixer") != 0) {
    bool zero = true;
    for (uint32_t i = 0; i < size; i++) {
      if (data[i] != 0) {
        zero = false;
        break;
      }
    }
    if (zero)
      ESP_LOGI("ua", "PADW %u B rc=%d task=%s t=%.1f", (unsigned) size, (int) e, tn, ua::now_ms());
  }
  return e;
}
}
