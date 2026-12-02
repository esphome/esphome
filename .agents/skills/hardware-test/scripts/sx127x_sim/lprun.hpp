#pragma once
// Long packet RX runner (esphome#18547) on the sxair SX127x model. Short radios get whole packets at once (deliver),
// long radios get packets streamed into the FIFO at the bitrate (sxair::stream). Each case sends n packets one at a
// time and checks what on_packet got. Lines: LP CASE (start), LP RESULT (counts), LP HEAP (soak), LP ALLDONE.
#include <esp_heap_caps.h>
#include "sxair.hpp"
#include "esphome/components/sx127x/sx127x.h"

namespace lp {
static volatile bool counting = false;
static TaskHandle_t loop_task = nullptr;
static volatile uint32_t allocs = 0, alloc_bytes = 0, frees = 0;
}  // namespace lp

extern "C" void IRAM_ATTR esp_heap_trace_alloc_hook(void *ptr, size_t size, uint32_t caps) {
  if (lp::counting && xTaskGetCurrentTaskHandle() == lp::loop_task) {
    lp::allocs = lp::allocs + 1;
    lp::alloc_bytes = lp::alloc_bytes + size;
  }
}
extern "C" void IRAM_ATTR esp_heap_trace_free_hook(void *ptr) {
  if (lp::counting && xTaskGetCurrentTaskHandle() == lp::loop_task)
    lp::frees = lp::frees + 1;
}

namespace lp {
using namespace esphome;
static const char *const TAG = "lp";
enum { R_FV, R_F32, R_LORA, R_L200, R_LLAM, R_L16, NR };
#ifdef LP_Q
static const char *const RN[NR] = {"fv", "f32", "lora", "l100", "llam", "l16"};
#else
static const char *const RN[NR] = {"fv", "f32", "lora", "l200", "llam", "l16"};
#endif
static sxair::Sx127x M[NR];
static sxair::PinSet P[NR];
static sx127x::SX127x *RADIO[NR]{};

enum Kind : uint8_t { SHORT, STREAM, SOAK, CFG };  // CFG: set_payload_length(len) + configure()
enum Hdr : uint8_t { H_NONE, H_LEN1, H_A5, H_MARK, H_LEN1_FF };
static constexpr uint16_t SAME = 0xFFFF;  // expect the whole packet
struct Case {
  const char *name;
  uint8_t r;
  Kind kind;
  uint16_t len;  // 0: cycle through LENS_*
  uint16_t cut;  // stream cut after this many bytes (0: none)
  Hdr hdr;
  uint16_t elen;  // expected delivered length: SAME, 0 (no delivery) or a length (a prefix of the packet)
  uint32_t br;    // 0: keep
  uint16_t n;
  uint16_t gap_ms;
  uint8_t block_ms;
  bool noise;
};
static const uint16_t LENS_FV[] = {1, 17, 40, 63};
static const uint16_t LENS_LORA[] = {1, 50, 128, 255};

static const Case CASES[] = {
    {"short_fsk_var", R_FV, SHORT, 0, 0, H_NONE, SAME, 0, 40, 30, 0, false},
    {"short_fsk_fix32", R_F32, SHORT, 32, 0, H_NONE, SAME, 0, 40, 30, 0, false},
    {"short_lora", R_LORA, SHORT, 0, 0, H_NONE, SAME, 0, 40, 30, 0, false},
#ifdef LP_Q
    // one 100 byte long radio next to short/LoRa radios: the shared buffer must stay at 255
    {"q_fix100_38k4", R_L200, STREAM, 100, 0, H_NONE, SAME, 0, 30, 30, 0, false},
    {"q_short_lora_again", R_LORA, SHORT, 0, 0, H_NONE, SAME, 0, 20, 30, 0, false},
    {"q_setlen2000", R_L200, CFG, 2000, 0, H_NONE, 0, 0, 0, 30, 0, false},
    {"q_fix100_after_2000", R_L200, STREAM, 100, 0, H_NONE, SAME, 0, 20, 30, 0, false},
#endif
#if defined(LP_LONG) && !defined(LP_Q)
    {"setlen2000", R_L200, CFG, 2000, 0, H_NONE, 0, 0, 0, 30, 0, false},
    {"fix200_after_2000", R_L200, STREAM, 200, 0, H_NONE, SAME, 38400, 10, 30, 0, false},
    // long fixed 200
    {"fix200_4k8", R_L200, STREAM, 200, 0, H_NONE, SAME, 4800, 30, 30, 0, false},
    {"fix200_38k4", R_L200, STREAM, 200, 0, H_NONE, SAME, 38400, 50, 30, 0, false},
    {"sweep_9k6", R_L200, STREAM, 200, 0, H_NONE, SAME, 9600, 30, 30, 0, false},
    {"sweep_19k2", R_L200, STREAM, 200, 0, H_NONE, SAME, 19200, 30, 30, 0, false},
    {"sweep_57k6", R_L200, STREAM, 200, 0, H_NONE, SAME, 57600, 30, 30, 0, false},
    {"sweep_76k8", R_L200, STREAM, 200, 0, H_NONE, SAME, 76800, 30, 30, 0, false},
    {"sweep_100k", R_L200, STREAM, 200, 0, H_NONE, SAME, 100000, 30, 30, 0, false},
    {"sweep_150k", R_L200, STREAM, 200, 0, H_NONE, SAME, 150000, 30, 30, 0, false},
    {"sweep_200k", R_L200, STREAM, 200, 0, H_NONE, SAME, 200000, 30, 30, 0, false},
    {"sweep_250k", R_L200, STREAM, 200, 0, H_NONE, SAME, 250000, 30, 30, 0, false},
    {"sweep_300k", R_L200, STREAM, 200, 0, H_NONE, SAME, 300000, 30, 30, 0, false},
    // a slow component blocking the loop every 20 ms at 38.4 kbps (64 bytes take 13.3 ms)
    {"block5_38k4", R_L200, STREAM, 200, 0, H_NONE, SAME, 38400, 20, 30, 5, false},
    {"block10_38k4", R_L200, STREAM, 200, 0, H_NONE, SAME, 38400, 20, 30, 10, false},
    {"block15_38k4", R_L200, STREAM, 200, 0, H_NONE, SAME, 38400, 20, 60, 15, false},
    // br 0 keeps 38.4 kbps without configure(), which would repair a receiver that overrun recovery left out of RX
    {"block20_38k4", R_L200, STREAM, 200, 0, H_NONE, SAME, 0, 20, 60, 20, false},
    {"after_block_38k4", R_L200, STREAM, 200, 0, H_NONE, SAME, 0, 10, 30, 0, false},
    // lambda: first byte is the length
    {"lam_len10", R_LLAM, STREAM, 10, 0, H_LEN1, SAME, 0, 20, 30, 0, false},
    {"lam_len100", R_LLAM, STREAM, 100, 0, H_LEN1, SAME, 0, 20, 30, 0, false},
    {"lam_len256", R_LLAM, STREAM, 256, 0, H_LEN1, SAME, 0, 20, 30, 0, false},
    {"lam_300_first255", R_LLAM, STREAM, 300, 0, H_LEN1_FF, 256, 0, 5, 30, 0, false},
    {"lam_len100_after", R_LLAM, STREAM, 100, 0, H_LEN1, SAME, 0, 5, 30, 0, false},
    // lambda with a 16 bit length after an 0xA5 tag, -1 for an 0xFF marker
    {"l16_len300", R_L16, STREAM, 300, 0, H_A5, SAME, 0, 10, 30, 0, false},
    {"l16_len1024", R_L16, STREAM, 1024, 0, H_A5, SAME, 0, 5, 30, 0, false},
    {"l16_len1100_over", R_L16, STREAM, 1100, 0, H_A5, 0, 0, 3, 60, 0, false},
    {"l16_after_over", R_L16, STREAM, 300, 0, H_A5, SAME, 0, 3, 30, 0, false},
    {"l16_marker_drop", R_L16, STREAM, 100, 0, H_MARK, 0, 0, 5, 60, 0, false},
    {"l16_after_marker", R_L16, STREAM, 100, 0, H_A5, SAME, 0, 5, 30, 0, false},
    // stall: the packet stops mid air
    {"stall_fix200_4k8", R_L200, STREAM, 200, 120, H_NONE, 0, 4800, 3, 400, 0, false},
    {"after_stall_4k8", R_L200, STREAM, 200, 0, H_NONE, SAME, 0, 3, 30, 0, false},
    {"stall_fix200_38k4", R_L200, STREAM, 200, 120, H_NONE, 0, 38400, 3, 200, 0, false},
    {"after_stall_38k4", R_L200, STREAM, 200, 0, H_NONE, SAME, 0, 3, 30, 0, false},
    {"stall_lam_50of100", R_LLAM, STREAM, 100, 50, H_LEN1, 0, 0, 3, 200, 0, false},
    {"after_stall_lam", R_LLAM, STREAM, 100, 0, H_LEN1, SAME, 0, 3, 30, 0, false},
    {"stall_l16_2of300", R_L16, STREAM, 300, 2, H_A5, 0, 0, 3, 200, 0, false},
    {"after_stall_l16", R_L16, STREAM, 300, 0, H_A5, SAME, 0, 3, 30, 0, false},
    // a receiver that keeps hearing noise after the cut (unlimited length format on a real chip, probably)
    {"stall_noise_38k4", R_L200, STREAM, 200, 120, H_NONE, 200, 38400, 3, 200, 0, true},
    {"after_noise_38k4", R_L200, STREAM, 200, 0, H_NONE, SAME, 0, 3, 30, 0, false},
// 10 minutes: l200 (200 bytes) and llam (1..256 bytes) in turn at 38.4 kbps
#ifndef LP_NOSOAK
    {"soak", R_L200, SOAK, 200, 0, H_NONE, SAME, 38400, 0, 20, 0, false},
#endif
#endif
};
static constexpr int NCASES = sizeof(CASES) / sizeof(CASES[0]);
static constexpr uint32_t SOAK_SECS = 600;
static constexpr uint32_t AIR_TIMEOUT_MS = 15000;  // a stream that never ends: count it missing and go on

// last delivery
static uint32_t got_n = 0;
static bool got_match = false;
static uint16_t got_len = 0;
static int got_first_diff = -1;
static float got_rssi = 0, got_snr = 0;
static uint32_t stray = 0;
static uint8_t expect[1200];
static uint16_t elen = 0;
static uint16_t ecmp = 0;  // leading bytes compared; a noise case only knows the bytes sent before the cut
static int ercv = -1;

#ifdef LP_Q
static_assert(sx127x::SX127X_PACKET_BUFFER_SIZE == 255, "a 100 byte long radio must not grow the shared buffer");
#endif

inline void rx(int r, const uint8_t *d, size_t n, float rssi, float snr) {
  if (r != ercv) {
    stray++;
    ESP_LOGW(TAG, "LP STRAY r=%s n=%u", RN[r], (unsigned) n);
    return;
  }
  got_n++;
  got_len = n;
  got_rssi = rssi;
  got_snr = snr;
  got_match = n == elen && memcmp(d, expect, ecmp) == 0;
  got_first_diff = -1;
  if (!got_match) {
    for (size_t i = 0; i < n && i < ecmp; i++)
      if (d[i] != expect[i]) {
        got_first_diff = i;
        break;
      }
  }
}

inline uint32_t heard(int r) {
  portENTER_CRITICAL(&sxair::MUX);
  const uint32_t v = M[r].streams_heard;
  portEXIT_CRITICAL(&sxair::MUX);
  return v;
}

inline void install(int i, spi::SPIComponent *bus, sx127x::SX127x *radio, int dio0, int dio1) {
  sxair::install_sx127x(bus, radio, &M[i], &P[i], RN[i], dio0);
  if (dio1 >= 0)
    sxair::add_streamer(&M[i], dio1);
  M[i].rssi = -71.5f;
  M[i].snr = 7.25f;
  RADIO[i] = radio;
}

// state
static int ci = -1;
static uint32_t k = 0, st = 0, t_mark = 0, t_case = 0, n0 = 0, n_judged = 0, heard0 = 0;
static uint8_t pk[1200];
static uint16_t plen = 0;
static int pr = 0;
static uint16_t pelen = 0;
static uint32_t c_ok, c_bad, c_missing, c_extra, c_delivered;
static float c_rssi_min, c_rssi_max;
static bool c_snr_nan, c_snr_set;
static float c_snr;
static uint32_t ov0[NR], ovb0[NR], ls0[NR], uf0[NR];
static uint32_t soak_ok[2], soak_bad[2], soak_missing[2], soak_last_heap = 0, soak_free0 = 0;
static bool done = false;
static uint32_t start_after = 0;

inline void heap_line(const char *label) {
  ESP_LOGI(TAG,
           "LP HEAP %s t=%us free=%u minfree=%u largest=%u allocs=%u alloc_bytes=%u frees=%u ok=%u/%u bad=%u/%u "
           "missing=%u/%u",
           label, (unsigned) ((millis() - t_case) / 1000), (unsigned) heap_caps_get_free_size(MALLOC_CAP_8BIT),
           (unsigned) heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT),
           (unsigned) heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), (unsigned) allocs, (unsigned) alloc_bytes,
           (unsigned) frees, (unsigned) soak_ok[0], (unsigned) soak_ok[1], (unsigned) soak_bad[0],
           (unsigned) soak_bad[1], (unsigned) soak_missing[0], (unsigned) soak_missing[1]);
}

inline void build_packet(const Case &c) {
  pr = c.r;
  plen = c.len;
  if (c.kind == SOAK) {
    if (k & 1) {
      pr = R_LLAM;
      plen = (k / 2) % 256 + 1;
    } else {
      pr = R_L200;
      plen = 200;
    }
  } else if (plen == 0) {
    plen = c.r == R_FV ? LENS_FV[k % 4] : LENS_LORA[k % 4];
  }
  const uint32_t seed = (uint32_t) ci * 977u + k * 131u;
  for (uint16_t i = 0; i < plen; i++)
    pk[i] = (uint8_t) (seed + i * 7u + (i >> 8) * 13u);
  Hdr h = c.kind == SOAK ? (pr == R_LLAM ? H_LEN1 : H_NONE) : c.hdr;
  switch (h) {
    case H_LEN1:
      pk[0] = (uint8_t) (plen - 1);
      break;
    case H_LEN1_FF:
      pk[0] = 0xFF;
      break;
    case H_A5:
      pk[0] = 0xA5;
      pk[1] = (uint8_t) ((plen - 3) >> 8);
      pk[2] = (uint8_t) (plen - 3);
      break;
    case H_MARK:
      pk[0] = 0xFF;
      break;
    default:
      break;
  }
  pelen = c.kind == SOAK ? plen : c.elen == SAME ? plen : c.elen;
  memcpy(expect, pk, pelen);
  elen = pelen;
  ecmp = c.noise && c.cut ? std::min(c.cut, pelen) : pelen;
  ercv = pr;
}

inline void case_result(const Case &c) {
  const int r = c.r;
  c_extra += got_n - n_judged;  // a delivery after the last packet was judged
  n_judged = got_n;
  c_bad += stray;  // a packet on the wrong radio is a routing bug
  char snr_buf[16];
  if (!c_snr_set)
    snprintf(snr_buf, sizeof(snr_buf), "-");
  else if (c_snr_nan)
    snprintf(snr_buf, sizeof(snr_buf), "nan");
  else
    snprintf(snr_buf, sizeof(snr_buf), "%.2f", c_snr);
  // the soak alternates R_L200 and R_LLAM, so its model counters cover both radios
  uint32_t ov = 0, ovb = 0, ls = 0, uf = 0, fmax = 0;
  for (int i : {r, (int) R_LLAM}) {
    ov += M[i].overruns - ov0[i];
    ovb += M[i].overrun_bytes - ovb0[i];
    ls += M[i].stream_lost_sync - ls0[i];
    uf += M[i].fifo_under - uf0[i];
    fmax = std::max<uint32_t>(fmax, M[i].fifo_max);
    if (c.kind != SOAK)
      break;
  }
  ESP_LOGI(TAG,
           "LP RESULT case=%s r=%s br=%u n=%u delivered=%u ok=%u bad=%u missing=%u extra=%u rssi=%.1f..%.1f snr=%s "
           "model_overruns=%u overrun_bytes=%u lost_sync=%u underflow=%u fifo_max=%u stray=%u secs=%u",
           c.name, RN[r], (unsigned) (c.br ? c.br : 0), (unsigned) c.n, (unsigned) c_delivered, (unsigned) c_ok,
           (unsigned) c_bad, (unsigned) c_missing, (unsigned) c_extra, c_delivered ? c_rssi_min : 0.0f,
           c_delivered ? c_rssi_max : 0.0f, snr_buf, (unsigned) ov, (unsigned) ovb, (unsigned) ls, (unsigned) uf,
           (unsigned) fmax, (unsigned) stray, (unsigned) ((millis() - t_case) / 1000));
}

inline void begin() {
  loop_task = xTaskGetCurrentTaskHandle();
  start_after = millis() + 3000;
}

// interval 20 ms
inline void tick() {
  if (done || start_after == 0 || (int32_t) (millis() - start_after) < 0)
    return;
  if (ci >= 0 && ci < NCASES && CASES[ci].block_ms)
    delayMicroseconds(CASES[ci].block_ms * 1000u);
  const uint32_t now = millis();
  if (ci < 0 || st == 99) {
    // next case
    if (ci >= 0)
      case_result(CASES[ci]);
    ci++;
    if (ci >= NCASES) {
      for (int i = 0; i < NR; i++)
        if (RADIO[i] != nullptr)
          ESP_LOGI(TAG,
                   "LP MODEL r=%s streams=%u heard=%u bad_cfg=%u bytes=%u overruns=%u lost_sync=%u underflow=%u "
                   "fifo_max=%u",
                   RN[i], (unsigned) M[i].streams, (unsigned) M[i].streams_heard, (unsigned) M[i].stream_bad_cfg,
                   (unsigned) M[i].stream_bytes, (unsigned) M[i].overruns, (unsigned) M[i].stream_lost_sync,
                   (unsigned) M[i].fifo_under, (unsigned) M[i].fifo_max);
      ESP_LOGI(TAG, "LP ALLDONE cases=%u", (unsigned) NCASES);
      done = true;
      return;
    }
    const Case &c = CASES[ci];
    ESP_LOGI(TAG, "LP CASE %s r=%s n=%u len=%u cut=%u br=%u block=%u", c.name, RN[c.r], (unsigned) c.n,
             (unsigned) c.len, (unsigned) c.cut, (unsigned) c.br, (unsigned) c.block_ms);
    if (c.kind == CFG) {
      RADIO[c.r]->set_payload_length(c.len);
      RADIO[c.r]->configure();
      ESP_LOGI(TAG, "LP CFG r=%s set_payload_length(%u) + configure() done, max_packet=%u", RN[c.r], (unsigned) c.len,
               (unsigned) RADIO[c.r]->get_max_packet_size());
      // a runtime configure() failure only sets a warning and retries
      if (RADIO[c.r]->is_failed() || RADIO[c.r]->status_has_warning())
        ESP_LOGE(TAG, "LP CFGBAD r=%s configure() failed", RN[c.r]);
    }
    bool br_bad = false;
    if (c.br != 0) {
      RADIO[c.r]->set_bitrate(c.br);
      RADIO[c.r]->set_deviation(std::max<uint32_t>(5000, c.br / 2));
      RADIO[c.r]->configure();
      if (c.kind == SOAK) {
        RADIO[R_LLAM]->set_bitrate(c.br);
        RADIO[R_LLAM]->configure();
      }
      const int chk[2] = {c.r, R_LLAM};  // the soak also programs R_LLAM
      for (int j = 0; j < (c.kind == SOAK ? 2 : 1); j++) {
        if (RADIO[chk[j]]->is_failed() || RADIO[chk[j]]->status_has_warning())
          ESP_LOGE(TAG, "LP CFGBAD r=%s configure() failed", RN[chk[j]]);
        portENTER_CRITICAL(&sxair::MUX);
        const uint32_t got = 32000000u / std::max<uint32_t>(1, (M[chk[j]].fsk[2] << 8) | M[chk[j]].fsk[3]);
        portEXIT_CRITICAL(&sxair::MUX);
        if (got + c.br / 50 < c.br || got > c.br + c.br / 50) {
          br_bad = true;
          ESP_LOGE(TAG, "LP BRMISMATCH r=%s want=%u programmed=%u", RN[chk[j]], (unsigned) c.br, (unsigned) got);
        }
      }
    }
    for (int i = 0; i < NR; i++) {
      ov0[i] = M[i].overruns;
      ovb0[i] = M[i].overrun_bytes;
      ls0[i] = M[i].stream_lost_sync;
      uf0[i] = M[i].fifo_under;
      M[i].fifo_max = 0;
      M[i].noise_after = false;
    }
    M[c.r].noise_after = c.noise;
    c_ok = c_missing = c_extra = c_delivered = 0;
    c_bad = br_bad ? 1 : 0;
    c_rssi_min = 1000;
    c_rssi_max = -1000;
    c_snr_set = c_snr_nan = false;
    stray = 0;
    k = 0;
    st = 0;
    t_case = now;
    n_judged = got_n;
    if (c.kind == SOAK) {
      soak_ok[0] = soak_ok[1] = soak_bad[0] = soak_bad[1] = soak_missing[0] = soak_missing[1] = 0;
    }
    t_mark = now;
    return;
  }
  const Case &c = CASES[ci];
  switch (st) {
    case 0: {  // settle, then send
      if (now - t_mark < c.gap_ms)
        return;
      if (got_n != n_judged) {  // a late or duplicate delivery after the packet was judged
        ESP_LOGW(TAG, "LP LATE case=%s k=%u deliveries=%u", c.name, (unsigned) k, (unsigned) (got_n - n_judged));
        c_extra += got_n - n_judged;
        n_judged = got_n;
      }
      if (c.kind == SOAK) {
        if (k == 20) {
          counting = true;
          // The hooks must count this probe, or allocs=0 below proves nothing.
          void *volatile probe = heap_caps_malloc(16, MALLOC_CAP_8BIT);
          heap_caps_free(probe);
          if (allocs == 0)
            ESP_LOGE(TAG, "LP NOHOOK: heap hooks are not compiled in");
          allocs = alloc_bytes = frees = 0;
          soak_free0 = heap_caps_get_free_size(MALLOC_CAP_8BIT);
          soak_last_heap = now;
          heap_line("soak_start");
        }
        if (now - t_case > SOAK_SECS * 1000) {
          counting = false;
          heap_line("soak_end");
          ESP_LOGI(TAG, "LP SOAK packets=%u free_delta=%d allocs=%u frees=%u", (unsigned) k,
                   (int) heap_caps_get_free_size(MALLOC_CAP_8BIT) - (int) soak_free0, (unsigned) allocs,
                   (unsigned) frees);
          st = 99;
          return;
        }
        if (counting && now - soak_last_heap >= 60000) {
          soak_last_heap = now;
          heap_line("soak");
        }
      } else if (k >= c.n) {
        st = 99;
        return;
      }
      build_packet(c);
      n0 = got_n;
      heard0 = heard(pr);
      if (c.kind == SHORT)
        sxair::deliver(&M[pr], pk, plen);
      else
        sxair::stream(&M[pr], pk, plen, c.cut);
      t_mark = now;
      st = 1;
      return;
    }
    case 1: {  // on air
      portENTER_CRITICAL(&sxair::MUX);
      const bool on_air = M[pr].streaming;
      const bool timeout = on_air && now - t_mark > AIR_TIMEOUT_MS;
      if (timeout) {
        M[pr].streaming = M[pr].ssynced = false;  // no stale sync or RSSI for the next case
        M[pr].signal = M[pr].jam;
      }
      portEXIT_CRITICAL(&sxair::MUX);
      if (timeout)
        ESP_LOGW(TAG, "LP TIMEOUT case=%s k=%u r=%s", c.name, (unsigned) k, RN[pr]);
      else if (c.kind != SHORT && on_air)
        return;
      t_mark = now;
      st = 2;
      return;
    }
    case 2: {  // after the gap, judge it
      if (now - t_mark < c.gap_ms)
        return;
      const uint32_t d = got_n - n0;
      const int slot = pr == R_LLAM ? 1 : 0;
      c_delivered += d;
      if (d > 0) {
        c_rssi_min = std::min(c_rssi_min, got_rssi);
        c_rssi_max = std::max(c_rssi_max, got_rssi);
        c_snr_set = true;
        c_snr_nan = std::isnan(got_snr);
        c_snr = got_snr;
      }
      bool bad = false;
      if (pelen == 0) {
        if (c.kind != SHORT && heard(pr) == heard0) {
          c_missing++;  // never heard: the discard path was not exercised
          bad = true;
        } else if (d > 0) {
          c_extra++;
          bad = true;
        } else {
          c_ok++;
        }
      } else if (d == 0) {
        c_missing++;
        bad = true;
        if (c.kind == SOAK)
          soak_missing[slot]++;
      } else if (d == 1 && got_match) {
        c_ok++;
        if (c.kind == SOAK)
          soak_ok[slot]++;
      } else {
        c_bad++;
        bad = true;
        if (c.kind == SOAK)
          soak_bad[slot]++;
      }
      if (bad && (c.kind != SOAK || soak_bad[0] + soak_bad[1] + soak_missing[0] + soak_missing[1] < 20))
        ESP_LOGW(TAG, "LP BADPKT case=%s k=%u r=%s sent=%u expect=%u deliveries=%u got_len=%u first_diff=%d", c.name,
                 (unsigned) k, RN[pr], (unsigned) plen, (unsigned) pelen, (unsigned) d, (unsigned) got_len,
                 got_first_diff);
      k++;
      n_judged = got_n;
      t_mark = now;
      st = 0;
      return;
    }
    default:
      return;
  }
}
}  // namespace lp
