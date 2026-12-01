#pragma once
// Speaker IDLE bench kit: speaker state monitor (1 ms poll, own task), I2S loopback capture analyzer
// (microphone data callback) and a beep writer task. Builds on trees with and without speaker STATE_IDLE / drain().
#include <atomic>
#include <cmath>
#include <cstdlib>
#include "esp_timer.h"
#include "driver/gpio.h"
#include "esp_rom_gpio.h"
#include "soc/gpio_sig_map.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esphome/core/log.h"
#include "esphome/components/speaker/speaker.h"
#if __has_include("esphome/components/microphone/microphone.h")
#include "esphome/components/microphone/microphone.h"
#define SPKIDLE_MIC
#endif
#include "esphome/components/audio/audio.h"

namespace spkidle {
static const char *const TAG = "si";
using esphome::speaker::Speaker;

inline double now_ms() { return (double) esp_timer_get_time() / 1000.0; }

// Reads the protected state_ through a pointer to member (legal from a derived class)
struct Peek : Speaker {
  static int state(Speaker *s) { return (int) (s->*(&Peek::state_)); }
};

template<class S> bool idle_of(S *s) {
  if constexpr (requires { s->is_played_out(); }) {
    return s->is_played_out();
  } else if constexpr (requires { s->is_idle(); }) {
    return s->is_idle();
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
    return "finish() (no drain() on this tree)";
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

struct Mon {
  const char *name;
  Speaker *spk;
  int state;
  bool idle;
  float vol;
};
inline Mon mons[8];
inline int n_mons = 0;
inline std::atomic<int64_t> last_mic_us{0};
inline bool clk_off_logged = false;

inline void add(const char *name, Speaker *s) {
  if (n_mons < 8) {
    mons[n_mons++] = Mon{name, s, -1, false, -1.0f};
  }
}

// Internal loopback: the RX port's slave inputs read the TX pads through the GPIO matrix (no jumpers)
inline int lb_port = -1, lb_bclk = -1, lb_ws = -1, lb_dout = -1;
inline void set_loopback(int rx_port, int bclk, int ws, int dout) {
  lb_bclk = bclk;
  lb_ws = ws;
  lb_dout = dout;
  lb_port = rx_port;
}
inline void reassert_loopback() {
  if (lb_port < 0)
    return;
  const int pins[3] = {lb_bclk, lb_ws, lb_dout};
  const uint32_t sig0[3] = {I2S0I_BCK_IN_IDX, I2S0I_WS_IN_IDX, I2S0I_SD_IN_IDX};
  const uint32_t sig1[3] = {I2S1I_BCK_IN_IDX, I2S1I_WS_IN_IDX, I2S1I_SD_IN_IDX};
  for (int i = 0; i < 3; i++) {
    gpio_input_enable((gpio_num_t) pins[i]);
    esp_rom_gpio_connect_in_signal(pins[i], lb_port == 0 ? sig0[i] : sig1[i], false);
  }
}

inline void mon_task(void *) {
  for (;;) {
    reassert_loopback();
    for (int i = 0; i < n_mons; i++) {
      Mon &m = mons[i];
      const int st = Peek::state(m.spk);
      const bool id = idle_of(m.spk);
      const float v = m.spk->get_volume();
      if (st != m.state) {
        ESP_LOGI(TAG, "ST %s %s->%s t=%.1f", m.name, m.state < 0 ? "-" : state_name(m.state), state_name(st), now_ms());
        m.state = st;
      }
      if (id != m.idle) {
        ESP_LOGI(TAG, "IDL %s %d t=%.1f", m.name, (int) id, now_ms());
        m.idle = id;
      }
      if (std::fabs(v - m.vol) > 0.0005f) {
        ESP_LOGI(TAG, "VOL %s %.3f t=%.1f", m.name, v, now_ms());
        m.vol = v;
      }
    }
    const int64_t lm = last_mic_us.load();
    if (lm != 0 && !clk_off_logged && esp_timer_get_time() - lm > 60000) {
      ESP_LOGI(TAG, "CLK off (no capture since t=%.1f) t=%.1f", lm / 1000.0, now_ms());
      clk_off_logged = true;
    }
    vTaskDelay(1);
  }
}

inline void start_monitor() { xTaskCreatePinnedToCore(mon_task, "simon", 4096, nullptr, 3, nullptr, 0); }

// ---- capture analyzer (16-bit stereo, left channel) ----
constexpr int LOW_TH = 150;    // audio present
constexpr int HIGH_TH = 1000;  // click marker at volume 0.5 (tone peaks ~360)
constexpr int64_t SEG_GAP_US = 15000;
inline uint32_t mic_rate = 48000;
inline int64_t prev_end_us = 0;
inline bool in_seg = false;
inline int64_t seg_start_us = 0, seg_last_us = 0;
inline int seg_peak = 0;
inline double seg_sq = 0;
inline uint32_t seg_n = 0, seg_zc = 0;
inline int prev_sample = 0;
inline bool in_click = false;
inline int64_t click_start_us = 0, click_last_us = 0;
inline int click_peak = 0;

inline void close_seg() {
  const double dur = (seg_last_us - seg_start_us) / 1000.0;
  const double f = dur > 0 ? (seg_zc / 2.0) / (dur / 1000.0) : 0;
  ESP_LOGI(TAG, "SEG start=%.1f end=%.1f dur=%.1f peak=%d rms=%.0f f=%.0f", seg_start_us / 1000.0, seg_last_us / 1000.0,
           dur, seg_peak, seg_n ? std::sqrt(seg_sq / seg_n) : 0.0, f);
  in_seg = false;
}

#ifdef SPKIDLE_MIC
inline void on_data(const esphome::microphone::AudioCapture &c) {
  const int64_t cb = esp_timer_get_time();
  const size_t frames = c.data.size() / 4;
  if (frames == 0)
    return;
  const double fus = 1e6 / mic_rate;
  int64_t t0 = c.capture_time_us != 0 ? c.capture_time_us : cb - (int64_t) (frames * fus);
  const int64_t lm = last_mic_us.load();
  if (prev_end_us != 0 && t0 - prev_end_us > 30000) {
    ESP_LOGI(TAG, "CLK gap %.1f ms (%.1f -> %.1f)", (t0 - prev_end_us) / 1000.0, prev_end_us / 1000.0, t0 / 1000.0);
  }
  if (clk_off_logged) {
    ESP_LOGI(TAG, "CLK on t=%.1f", t0 / 1000.0);
    clk_off_logged = false;
  }
  (void) lm;
  const int16_t *s = reinterpret_cast<const int16_t *>(c.data.data());
  for (size_t i = 0; i < frames; i++) {
    const int64_t t = t0 + (int64_t) (i * fus);
    const int v = s[2 * i];
    const int a = std::abs(v);
    if (in_seg && t - seg_last_us > SEG_GAP_US)
      close_seg();
    if (in_click && t - click_last_us > 3000) {
      ESP_LOGI(TAG, "CLICK start=%.1f end=%.1f peak=%d", click_start_us / 1000.0, click_last_us / 1000.0, click_peak);
      in_click = false;
    }
    if (a > LOW_TH) {
      if (!in_seg) {
        in_seg = true;
        seg_start_us = t;
        seg_peak = 0;
        seg_sq = 0;
        seg_n = 0;
        seg_zc = 0;
      }
      seg_last_us = t;
    }
    if (in_seg) {
      if (a > seg_peak)
        seg_peak = a;
      seg_sq += (double) v * v;
      seg_n++;
      if ((v >= 0) != (prev_sample >= 0))
        seg_zc++;
    }
    if (a > HIGH_TH) {
      if (!in_click) {
        in_click = true;
        click_start_us = t;
        click_peak = 0;
      }
      click_last_us = t;
      if (a > click_peak)
        click_peak = a;
    }
    prev_sample = v;
  }
  prev_end_us = t0 + (int64_t) (frames * fus);
  last_mic_us.store(prev_end_us);
}

#endif  // SPKIDLE_MIC

// ---- beep writer: tone, 50 ms silence, 10 ms click, then end mode ----
struct Beep {
  Speaker *spk;
  uint32_t ms;
  int amp;
  float freq;
  int end_mode;  // 0 none, 1 drain, 2 finish, 3 stop
};
inline Beep beep_req;
inline uint32_t beep_rate = 48000;
inline std::atomic<bool> beep_busy{false};

inline void beep_task(void *) {
  Beep b = beep_req;
  const uint32_t sr = beep_rate;
  if (b.spk->get_audio_stream_info().get_sample_rate() != sr) {
    // A running (idle) speaker keeps its format, so stop it first
    b.spk->stop();
    for (int i = 0; i < 100 && !b.spk->is_stopped(); i++)
      vTaskDelay(pdMS_TO_TICKS(10));
    b.spk->set_audio_stream_info(esphome::audio::AudioStreamInfo(16, 2, sr));
    ESP_LOGI(TAG, "BEEP rate %u t=%.1f", (unsigned) sr, now_ms());
  }
  static int16_t buf[2 * 480];
  const uint32_t tone_frames = sr * b.ms / 1000, gap = sr / 20, click = sr / 100;
  const uint32_t total = tone_frames + gap + click;
  uint32_t n = 0;
  ESP_LOGI(TAG, "BEEP begin %u ms f=%.0f amp=%d end=%d t=%.1f", (unsigned) b.ms, b.freq, b.amp, b.end_mode, now_ms());
  while (n < total) {
    uint32_t k = 0;
    for (; k < 480 && n + k < total; k++) {
      const uint32_t j = n + k;
      int v = 0;
      if (j < tone_frames)
        v = (int) (b.amp * sinf(2.0f * (float) M_PI * b.freq * (float) j / (float) sr));
      else if (j >= tone_frames + gap)
        v = (int) (30000 * sinf(2.0f * (float) M_PI * 2000.0f * (float) j / (float) sr));
      buf[2 * k] = buf[2 * k + 1] = (int16_t) v;
    }
    size_t off = 0, len = k * 4;
    int tries = 0;
    while (off < len && tries < 400) {
      const size_t w = b.spk->play(reinterpret_cast<uint8_t *>(buf) + off, len - off, pdMS_TO_TICKS(25));
      if (w == 0)
        vTaskDelay(pdMS_TO_TICKS(5));  // never spin: a write that returns at once would starve the loop
      off += w;
      tries++;
    }
    if (off < len) {
      ESP_LOGW(TAG, "BEEP write stalled at frame %u", (unsigned) n);
      break;
    }
    n += k;
  }
  ESP_LOGI(TAG, "BEEP written t=%.1f", now_ms());
  const char *what = "none";
  switch (b.end_mode) {
    case 1:
      what = drain_of(b.spk);
      break;
    case 2:
      b.spk->finish();
      what = "finish()";
      break;
    case 3:
      b.spk->stop();
      what = "stop()";
      break;
    default:
      break;
  }
  ESP_LOGI(TAG, "BEEP end %s t=%.1f", what, now_ms());
  beep_busy = false;
  vTaskDelete(nullptr);
}

inline void beep(Speaker *s, uint32_t ms, int amp, float freq, int end_mode) {
  if (beep_busy.exchange(true)) {
    ESP_LOGW(TAG, "BEEP busy");
    return;
  }
  if (s->is_stopped())
    s->set_audio_stream_info(esphome::audio::AudioStreamInfo(16, 2, beep_rate));
  beep_req = Beep{s, ms, amp, freq, end_mode};
  xTaskCreatePinnedToCore(beep_task, "sibeep", 4096, nullptr, 2, nullptr, 0);
}

}  // namespace spkidle
