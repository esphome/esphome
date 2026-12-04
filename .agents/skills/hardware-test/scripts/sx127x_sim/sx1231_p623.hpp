#pragma once
// SPI record (esphome#23623) (MOSI|MISO per CS window) of setup, configure() and TX/RX on two simulated SX1231,
// variable length sizes 1..64 then fixed length 1..64 both ways, with on_packet bytes and RSSI checked.
// Record keys (sx1231_spcmp.py): s=0 boot/setup, s=1..64 variable, s=100+L configure fixed L, s=200+L fixed TX/RX,
// s=300 configure back to variable, s=301 variable 64 after it.
#include <cmath>
#include "sx1231_sprec.hpp"

namespace p6 {
using namespace esphome;
static const char *const TAG = "p6";
using sp::MA;
using sp::MB;
inline sx1231::SX1231 *radio(int r) { return r == 0 ? sp::C.ra : sp::C.rb; }
inline sp::Rec &model(int r) { return r == 0 ? MA : MB; }

static uint32_t got[2]{}, bad_bytes[2]{}, bad_rssi[2]{}, bad_snr[2]{}, extra[2]{};
static int expect_len = -1, expect_to = -1;
static float expect_rssi = 0;
static uint32_t refused = 0, bad_refuse = 0, tx_err = 0, lost = 0;
static uint32_t lambda_calls[2]{};

// on_packet lambda
inline void seen(int r, const uint8_t *d, size_t n, float rssi, float snr) {
  lambda_calls[r]++;
  if (r != expect_to || (int) n != expect_len) {
    extra[r]++;
    ESP_LOGW(TAG, "P6 UNEXPECTED on_%c len=%u expect_to=%d expect_len=%d", r ? 'B' : 'A', (unsigned) n, expect_to,
             expect_len);
    return;
  }
  bool ok = n >= 1 && d[0] == 0xA7;
  for (size_t i = 1; ok && i < n; i++)
    ok = d[i] == (uint8_t) (i * 31 + n);
  const bool rssi_ok = std::fabs(rssi - expect_rssi) < 0.01f;
  const bool snr_ok = std::isnan(snr);
  got[r]++;
  expect_to = -1;  // a second callback for this packet counts as extra
  if (!ok)
    bad_bytes[r]++;
  if (!rssi_ok)
    bad_rssi[r]++;
  if (!snr_ok)
    bad_snr[r]++;
  ESP_LOGI(TAG, "P6 RX on_%c len=%u bytes_ok=%d rssi=%.1f expect=%.1f snr_nan=%d", r ? 'B' : 'A', (unsigned) n, ok,
           rssi, expect_rssi, snr_ok);
}

inline void start_rec() {
  MA.start();
  MB.start();
}
inline void stop_dump(int s, int from) {
  MA.stop();
  MB.stop();
  sp::dump(MA, "A", s, from);
  sp::dump(MB, "B", s, from);
}

static uint8_t buf[70];
static int phase = 0, idx = 0, step = 0;
static uint32_t t_next = 8000, t0 = 0, got0 = 0;

inline void cfg(uint8_t len, int key) {
  start_rec();
  for (int r = 0; r < 2; r++) {
    radio(r)->set_payload_length(len);
    radio(r)->configure();
  }
  stop_dump(key, 0);
  ESP_LOGI(TAG, "P6 CFG len=%u warn_a=%d warn_b=%d", len, radio(0)->status_has_warning(),
           radio(1)->status_has_warning());
}

// returns true when the send is finished and dumped
inline bool xfer(uint32_t now, int size, int from, int key) {
  const int to = 1 - from;
  switch (step) {
    case 0: {
      buf[0] = 0xA7;
      for (int i = 1; i < size; i++)
        buf[i] = (uint8_t) (i * 31 + size);
      // half-dB RSSI values that change per packet; the receiver reads -2 * rssi from RegRssiValue
      expect_rssi = -(30.0f + (float) ((size * 7 + from * 13 + key) % 90)) - ((size + from) % 2 ? 0.5f : 0.0f);
      portENTER_CRITICAL(&sxair::MUX);
      model(to).rssi = expect_rssi;
      portEXIT_CRITICAL(&sxair::MUX);
      expect_len = size;
      expect_to = to;
      got0 = got[to];
      start_rec();
      const int rc = (int) radio(from)->transmit_packet(buf, size);
      if (rc != 0) {
        tx_err++;
        ESP_LOGW(TAG, "P6 TX s=%d from=%c rc=%d", key, from ? 'B' : 'A', rc);
      }
      t0 = now;
      step = 1;
      return false;
    }
    case 1:
      if (got[to] == got0 && now - t0 < 800)
        return false;
      t_next = now + 40;
      step = 2;
      return false;
    case 2: {
      const bool d = got[to] != got0;
      if (!d)
        lost++;
      ESP_LOGI(TAG, "SPX s=%d from=%c delivered=%d", key, from ? 'B' : 'A', d);
      stop_dump(key, from);
      expect_to = -1;
      step = 0;
      t_next = now + 60;
      return true;
    }
  }
  return false;
}

// Wrong size in fixed mode must be refused with no SPI traffic on either radio
inline void wrong_size(int len, int size) {
  start_rec();
  buf[0] = 0xA7;
  const int rc = (int) radio(0)->transmit_packet(buf, size);
  MA.stop();
  MB.stop();
  if (rc != 0 && MA.total == 0 && MB.total == 0) {
    refused++;
  } else {
    bad_refuse++;
  }
  ESP_LOGI(TAG, "P6 WRONGSIZE fixed=%d size=%d rc=%d windows_a=%u", len, size, rc, (unsigned) MA.total);
}

inline void run() {
  const uint32_t now = millis();
  if (now < t_next)
    return;
  switch (phase) {
    case 0:  // setup record from on_boot 1100 up to now
      stop_dump(0, 0);
      phase = 1;
      idx = 0;
      return;
    case 1:  // variable length 1..64 both ways
      if (idx >= 128) {
        phase = 2;
        idx = 0;
        return;
      }
      if (xfer(now, idx / 2 + 1, idx % 2, idx / 2 + 1))
        idx++;
      return;
    case 2: {  // fixed length L: configure, A->B, B->A
      if (idx >= 64 * 3) {
        phase = 3;
        return;
      }
      const int len = idx / 3 + 1, sub = idx % 3;
      if (sub == 0) {
        cfg(len, 100 + len);
        if (len == 1 || len == 32 || len == 64)
          wrong_size(len, len == 64 ? 63 : len + 1);
        idx++;
        t_next = now + 60;
        return;
      }
      if (xfer(now, len, sub - 1, 200 + len))
        idx++;
      return;
    }
    case 3:
      cfg(0, 300);
      phase = 4;
      idx = 0;
      return;
    case 4:
      if (idx >= 2) {
        phase = 5;
        return;
      }
      if (xfer(now, 64, idx, 301))
        idx++;
      return;
    case 5:
      for (int r = 0; r < 2; r++)
        sxair::log_sx1231("final", &model(r));
      ESP_LOGI(TAG,
               "P6RESULT got_a=%u got_b=%u bad_bytes=%u/%u bad_rssi=%u/%u bad_snr=%u/%u extra=%u/%u lambda=%u/%u "
               "lost=%u tx_err=%u refused=%u bad_refuse=%u warn=%d/%d",
               (unsigned) got[0], (unsigned) got[1], (unsigned) bad_bytes[0], (unsigned) bad_bytes[1],
               (unsigned) bad_rssi[0], (unsigned) bad_rssi[1], (unsigned) bad_snr[0], (unsigned) bad_snr[1],
               (unsigned) extra[0], (unsigned) extra[1], (unsigned) lambda_calls[0], (unsigned) lambda_calls[1],
               (unsigned) lost, (unsigned) tx_err, (unsigned) refused, (unsigned) bad_refuse,
               radio(0)->status_has_warning(), radio(1)->status_has_warning());
      ESP_LOGI(TAG, "P6DONE");
      phase = 6;
      return;
    default:
      return;
  }
}
}  // namespace p6
