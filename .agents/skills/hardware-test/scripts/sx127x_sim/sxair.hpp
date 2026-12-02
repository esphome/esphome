#pragma once
// Several fake radios in one ESP32 firmware, joined by a simulated air (esphome#21110). Each radio has its own software
// SPI bus whose CLK/MOSI/MISO and the radio's CS (and reset, busy) are fake GPIOPins swapped in at on_boot priority
// 1100, before the bus's setup, so no SPI pad is ever driven. Only the interrupt pad (SX127x DIO0, SX126x DIO1) is
// real: it is switched to input/output after the radio's setup and driven by the model, so the driver's rising edge
// interrupt fires.
//
// Air: a packet one radio sends lands, after its airtime (worked out from the sender's registers or commands), in every
// other radio that was receiving in the same modulation for the whole airtime, with the receiver's rssi/snr knobs.
// While it is on air each receiver shows a signal: SX127x LoRa RegModemStat (signal detected, synchronized, header
// valid), SX127x FSK RegIrqFlags1 SyncAddressMatch (kept until the packet is read), SX126x IRQ preamble/sync/header
// valid (when in the IRQ mask). Two overlapping senders collide: receivers get a CRC error. Knobs: drop_next (packets
// nobody hears), corrupt_next (CRC error at the receiver), per radio jam (a signal with no packet, for ms or forever),
// tx_never. Counters: tx_over_signal counts sends started while that radio showed a signal (what listen before talk
// prevents).
#include <driver/gpio.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <cmath>
#include <cstdlib>
#include "esphome/components/spi/spi.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "spibits.hpp"

namespace sxair {
using namespace esphome;
static const char *const TAG = "sxair";
static portMUX_TYPE MUX = portMUX_INITIALIZER_UNLOCKED;

inline uint32_t now_us() { return (uint32_t) esp_timer_get_time(); }

struct Radio;
struct Air {
  Radio *r[8]{};
  int n{0};
  uint32_t drop_next{0}, corrupt_next{0};
  uint32_t dropped{0}, corrupted{0}, collisions{0};
  esp_timer_handle_t timer{nullptr};
  void begin_tx_locked(Radio *x, uint16_t len);
  void end_tx_locked(Radio *x);
  void abort_tx_locked(Radio *x);
  void left_rx_locked(Radio *y);
} AIR;

inline uint32_t lora_airtime_us(uint8_t sf, uint32_t bw_hz, uint8_t cr, uint16_t preamble, bool crc, bool implicit,
                                bool ldro, uint16_t len) {
  const double ts = (double) (1u << sf) / bw_hz;
  const int de = ldro ? 1 : 0;
  double num = 8.0 * len - 4.0 * sf + 28 + (crc ? 16 : 0) - (implicit ? 20 : 0);
  double sym = 8 + std::max(std::ceil(num / (4.0 * (sf - 2 * de))) * (cr + 4), 0.0);
  return (uint32_t) ((preamble + 4.25 + sym) * ts * 1e6);
}

struct Radio {
  const char *name{"?"};
  int dio_gpio{-1};
  bool drive{false}, dio{false};
  // second interrupt pad (SX127x FSK DIO1 for long packets, #18547); -1 when not wired
  int dio1_gpio{-1};
  bool dio1_drive{false}, dio1{false};
  // sending
  bool on_air{false};
  uint32_t air_end_us{0};
  bool tx_never{false};
  // receiving
  int incoming{-1};  // index of the sender being heard
  bool collided{false}, left_mid{false};
  bool jam{false};
  uint32_t jam_until_us{0};  // 0: until cleared
  float rssi{-80.0f}, snr{7.25f};
  int index{0};
  // counters
  uint32_t tx{0}, rx_ok{0}, rx_crc{0}, rx_collision{0}, rx_left{0}, rx_too_long{0}, tx_over_signal{0}, tx_aborted{0};
  uint16_t last_tx_len{0}, last_rx_len{0};
  uint32_t fifo_over{0}, fifo_under{0};  // FSK FIFO writes dropped when full, reads when empty
  // Both radios share one main loop, so a packet that lands while the previous one is still unread (the loop was busy
  // sending on the other radio) is held here and handed over once the driver has read the previous one. A real peer
  // reads its own radio in time; this keeps the shared loop from losing packets that two devices would not.
  static constexpr int QN = 8;
  uint8_t q[QN][256];
  uint16_t qlen[QN]{};
  bool qcrc[QN]{};
  int qhead{0}, qcount{0};
  uint32_t queued{0}, queue_full{0};
  uint32_t last_spi_us{0};  // a held packet is handed over only after the driver has finished its reads
  uint32_t last_tx_air_us{0}, last_tx_end_ms{0};
  // the last send started while this radio showed a signal: when, and how long the signal had been showing
  uint32_t over_ms{0}, over_signal_age_us{0}, signal_since_us{0};
  int over_from{-1};
  bool over_jam{false};

  virtual bool listening() = 0;
  virtual bool lora() = 0;
  virtual uint32_t airtime_us(uint16_t len) = 0;
  virtual bool crc_on() = 0;
  virtual void show_signal_locked(bool on) = 0;
  virtual bool signal_visible() = 0;
  virtual void tx_done_locked() = 0;
  virtual void update_dio_locked() = 0;
  virtual bool unread_locked() = 0;
  virtual void put_locked(const uint8_t *data, uint16_t len, bool crc_error) = 0;
  void deliver_locked(const uint8_t *data, uint16_t len, bool crc_error) {
    if (this->unread_locked() || this->qcount > 0) {
      if (this->qcount == QN) {
        this->queue_full++;
        return;
      }
      int i = (this->qhead + this->qcount) % QN;
      memcpy(this->q[i], data, len);
      this->qlen[i] = len;
      this->qcrc[i] = crc_error;
      this->qcount++;
      this->queued++;
      this->show_signal_locked(this->jam);  // the packet is over; it waits in the hold queue
      return;
    }
    this->put_locked(data, len, crc_error);
  }
  // After every SPI transaction: hand over a held packet once the previous one is read
  void drain_locked() {
    if (this->qcount == 0 || this->unread_locked() || !this->listening())
      return;
    int i = this->qhead;
    this->qhead = (this->qhead + 1) % QN;
    this->qcount--;
    this->put_locked(this->q[i], this->qlen[i], this->qcrc[i]);
  }
  void refresh_signal_locked() {
    const bool on = this->jam || this->incoming >= 0;
    if (on && !this->signal_visible())
      this->signal_since_us = now_us();
    this->show_signal_locked(on);
  }
  void set_dio_locked(bool level) {
    this->dio = level;
    if (this->drive)
      gpio_set_level((gpio_num_t) this->dio_gpio, level);
  }
};

inline void Air::begin_tx_locked(Radio *x, uint16_t len) {
  x->tx++;
  x->last_tx_len = len;
  if (x->signal_visible()) {
    x->tx_over_signal++;
    x->over_ms = millis();
    x->over_signal_age_us = now_us() - x->signal_since_us;
    x->over_from = x->incoming;
    x->over_jam = x->jam;
  }
  if (x->incoming >= 0)
    x->left_mid = true;  // it stops hearing the packet it was receiving
  x->on_air = true;
  x->last_tx_air_us = x->airtime_us(len);
  x->air_end_us = now_us() + (x->tx_never ? 0x7FFFFFFF : x->last_tx_air_us);
  bool heard = true;
  if (this->drop_next > 0) {
    this->drop_next--;
    this->dropped++;
    heard = false;
  }
  for (int i = 0; i < this->n; i++) {
    Radio *y = this->r[i];
    if (y == x)
      continue;
    if (y->incoming >= 0) {
      y->collided = true;  // two senders at once
      this->collisions++;
      continue;
    }
    if (!heard || y->on_air || !y->listening() || y->lora() != x->lora())
      continue;
    y->incoming = x->index;
    y->collided = y->left_mid = false;
    y->refresh_signal_locked();
  }
}

inline void Air::end_tx_locked(Radio *x) {
  x->on_air = false;
  x->last_tx_end_ms = millis();
  x->tx_done_locked();
}

inline void Air::abort_tx_locked(Radio *x) {
  if (!x->on_air)
    return;
  x->on_air = false;
  x->tx_aborted++;
  for (int i = 0; i < this->n; i++) {
    Radio *y = this->r[i];
    if (y->incoming == x->index) {
      y->incoming = -1;
      y->refresh_signal_locked();
    }
  }
}

inline void Air::left_rx_locked(Radio *y) {
  if (y->incoming >= 0)
    y->left_mid = true;
}

// The sender's bytes, kept per sender for delivery at the end of the airtime
static uint8_t TX_PAYLOAD[8][256];

inline void air_tick(void *) {
  portENTER_CRITICAL(&MUX);
  const uint32_t t = now_us();
  for (int i = 0; i < AIR.n; i++) {
    Radio *x = AIR.r[i];
    if (x->jam && x->jam_until_us != 0 && (int32_t) (t - x->jam_until_us) >= 0) {
      x->jam = false;
      x->refresh_signal_locked();
    }
    if ((int32_t) (t - x->last_spi_us) > 3000)
      x->drain_locked();
    if (!x->on_air || (int32_t) (t - x->air_end_us) < 0)
      continue;
    AIR.end_tx_locked(x);
    for (int j = 0; j < AIR.n; j++) {
      Radio *y = AIR.r[j];
      if (y->incoming != x->index)
        continue;
      y->incoming = -1;
      if (y->collided) {
        y->rx_collision++;
        y->collided = false;
        y->refresh_signal_locked();
        if (y->listening())
          y->deliver_locked(TX_PAYLOAD[i], x->last_tx_len, true);
      } else if (y->left_mid || !y->listening()) {
        y->rx_left++;
        y->left_mid = false;
        y->refresh_signal_locked();
      } else {
        bool bad = false;
        if (AIR.corrupt_next > 0) {
          AIR.corrupt_next--;
          AIR.corrupted++;
          bad = true;
        }
        y->deliver_locked(TX_PAYLOAD[i], x->last_tx_len, bad);
      }
    }
  }
  portEXIT_CRITICAL(&MUX);
}

inline void start_tx_locked(Radio *x, const uint8_t *data, uint16_t len) {
  memcpy(TX_PAYLOAD[x->index], data, len);
  AIR.begin_tx_locked(x, len);
}

using spibits::NopPin;
using spibits::PinSet;

// A model behind fake SPI pins, its hooks run under the air's lock
struct AirChip : spibits::SpiChip {
  void lock() override { portENTER_CRITICAL(&MUX); }
  void unlock() override { portEXIT_CRITICAL(&MUX); }
};

// ---------------------------------------------------------------- SX127x
struct Sx127x : Radio, AirChip {
  uint8_t fsk[128]{}, lr[128]{};
  uint8_t opmode{0x09};
  uint8_t lfifo[256]{};
  uint8_t ffifo[64]{};
  uint8_t fhead{0}, fcount{0};
  uint8_t irq{0};
  bool payload_ready{false}, packet_sent{false}, tx_active{false}, sync_hold{false}, signal{false};
  uint8_t rx_len{0}, raw_rssi{0};
  int8_t raw_snr{0};
  uint8_t addr{0};
  // Long packets (#18547): a packet streamed into the FSK FIFO byte by byte at the bitrate in RegBitrate, after the
  // preamble and sync word airtime. FifoLevel/FifoEmpty/FifoFull/FifoOverrun in RegIrqFlags2, DIO1 per RegDioMapping1
  // bits 5:4 (00 FifoLevel, 01 FifoEmpty, 10 FifoFull). A byte that lands on a full FIFO is lost and sets FifoOverrun;
  // writing FifoOverrun clears the flag and the FIFO; with the unlimited length format the FIFO survives RX re-entry,
  // so only that write or sleep empties it. Leaving RX mid packet loses the rest of it. noise_after: once the packet
  // ends (or is cut), keep feeding random bytes while the receiver stays in RX, as an unlimited length receiver
  // probably does on a real chip.
  bool overrun{false};
  uint32_t overruns{0}, overrun_bytes{0};
  uint8_t sdata[1200];
  uint16_t slen{0}, spos{0}, scut{0};
  bool streaming{false}, ssynced{false}, sheard{false}, noise_after{false};
  uint32_t st0_us{0}, spre_us{0}, sbr{0}, snoise_bytes{0};
  uint32_t streams{0}, streams_heard{0}, stream_bytes{0}, stream_lost_sync{0}, stream_bad_cfg{0};
  uint8_t fifo_max{0};
  uint8_t fifo_thresh() const { return fsk[0x35] & 0x3F; }
  uint16_t fsk_payload_len() const { return ((fsk[0x31] & 7) << 8) | fsk[0x32]; }
  // packet mode with the unlimited length format (fixed, PayloadLength 0), as a long packet needs
  bool unlimited_fmt() const { return !(fsk[0x30] & 0x80) && (fsk[0x31] & 0x40) && fsk_payload_len() == 0; }

  bool is_lora_mode() const { return (opmode & 0x80) != 0; }
  uint8_t mode() const { return opmode & 7; }
  static bool common(uint8_t a) { return a == 0x01 || (a >= 0x06 && a <= 0x0C) || a >= 0x40; }
  uint8_t *bank(uint8_t a) { return (common(a) || !is_lora_mode()) ? &fsk[a] : &lr[a]; }

  bool listening() override { return mode() == 5; }
  bool lora() override { return is_lora_mode(); }
  bool crc_on() override { return is_lora_mode() ? (lr[0x1E] & 0x04) != 0 : (fsk[0x30] & 0x10) != 0; }
  uint32_t freq_hz() { return (uint32_t) ((((uint64_t) fsk[6] << 16) | (fsk[7] << 8) | fsk[8]) * 32000000ULL >> 19); }
  uint32_t airtime_us(uint16_t len) override {
    if (is_lora_mode()) {
      static const uint32_t BW[10] = {7800, 10400, 15600, 20800, 31250, 41700, 62500, 125000, 250000, 500000};
      uint8_t bwc = lr[0x1D] >> 4;
      return lora_airtime_us(lr[0x1E] >> 4, BW[bwc < 10 ? bwc : 7], (lr[0x1D] >> 1) & 7, (lr[0x20] << 8) | lr[0x21],
                             crc_on(), lr[0x1D] & 1, (lr[0x26] >> 3) & 1, len);
    }
    uint32_t br = 32000000u / std::max<uint32_t>(1, (fsk[2] << 8) | fsk[3]);
    uint32_t bytes = ((fsk[0x25] << 8) | fsk[0x26]) + ((fsk[0x27] & 0x10) ? (fsk[0x27] & 7) + 1 : 0) +
                     ((fsk[0x30] & 0x80) ? 1 : 0) + len + (crc_on() ? 2 : 0);
    return (uint32_t) ((uint64_t) bytes * 8 * 1000000 / br);
  }
  void show_signal_locked(bool on) override {
    signal = on;
    if (!on && !payload_ready)
      sync_hold = false;
  }
  bool signal_visible() override { return signal || (!is_lora_mode() && sync_hold); }

  void update_dio_locked() override {
    bool lvl;
    if (is_lora_mode()) {
      const uint8_t map = fsk[0x40] & 0xC0;
      lvl = map == 0x40 ? (irq & 0x08) != 0 : map == 0x00 ? (irq & 0x40) != 0 : false;
    } else {
      lvl = mode() == 3 ? packet_sent : payload_ready;
      if (dio1_gpio >= 0) {
        const uint8_t m1 = (fsk[0x40] >> 4) & 3;
        const bool l1 = m1 == 0 ? fcount > fifo_thresh() : m1 == 1 ? fcount == 0 : m1 == 2 ? fcount == 64 : false;
        dio1 = l1;
        if (dio1_drive)
          gpio_set_level((gpio_num_t) dio1_gpio, l1);
      }
    }
    set_dio_locked(lvl);
  }

  void ffifo_push(uint8_t v) {
    if (fcount == 64) {
      fifo_over++;
      if (!overrun)
        overruns++;
      overrun = true;
      overrun_bytes++;
      return;
    }
    ffifo[(fhead + fcount) % 64] = v;
    fcount++;
    if (fcount > fifo_max)
      fifo_max = fcount;
  }
  // Start a packet on air towards this receiver only, at the bitrate in its own registers
  void stream_start_locked(const uint8_t *d, uint16_t len, uint16_t cut) {
    len = std::min<uint16_t>(len, sizeof(sdata));
    memcpy(sdata, d, len);
    slen = len;
    scut = cut ? std::min(cut, len) : len;
    spos = 0;
    sbr = 32000000u / std::max<uint32_t>(1, (fsk[2] << 8) | fsk[3]);
    const uint32_t pre = ((fsk[0x25] << 8) | fsk[0x26]) + ((fsk[0x27] & 0x10) ? (fsk[0x27] & 7) + 1 : 0);
    spre_us = (uint32_t) ((uint64_t) pre * 8 * 1000000 / sbr);
    st0_us = now_us();
    streaming = true;
    ssynced = sheard = false;
    snoise_bytes = 0;
    streams++;
  }
  void stream_tick_locked(uint32_t t) {
    if (!streaming)
      return;
    const int32_t el = (int32_t) (t - st0_us - spre_us);
    if (el < 0)
      return;
    if (spos == 0 && !sheard) {
      if (!listening() || is_lora_mode()) {
        streaming = false;  // nobody heard the sync word
        return;
      }
      if (!unlimited_fmt()) {
        streaming = false;
        stream_bad_cfg++;
        return;
      }
      ssynced = sheard = true;
      signal = true;
      streams_heard++;
    }
    if (ssynced && !listening()) {
      ssynced = false;
      stream_lost_sync++;
      refresh_signal_locked();
    }
    const uint32_t due = (uint32_t) ((uint64_t) el * sbr / 8000000);
    bool changed = false;
    while (spos < due) {
      if (spos < scut) {
        if (ssynced) {
          ffifo_push(sdata[spos]);
          stream_bytes++;
          changed = true;
        }
      } else if (noise_after && ssynced && snoise_bytes < 2048) {
        ffifo_push((uint8_t) esp_random());
        snoise_bytes++;
        changed = true;
      } else {
        break;
      }
      spos++;
    }
    if (spos >= scut && (!noise_after || !ssynced || snoise_bytes >= 2048)) {
      streaming = false;
      ssynced = false;
      signal = jam;
    }
    if (changed)
      update_dio_locked();
  }
  uint8_t ffifo_pop() {
    if (fcount == 0) {
      fifo_under++;
      return 0;
    }
    uint8_t v = ffifo[fhead];
    fhead = (fhead + 1) % 64;
    fcount--;
    return v;
  }
  void ffifo_clear() {
    fhead = fcount = 0;
    payload_ready = false;
    sync_hold = false;
  }

  bool unread_locked() override { return is_lora_mode() ? (irq & 0x40) != 0 : payload_ready; }
  void put_locked(const uint8_t *data, uint16_t len, bool crc_error) override {
    signal = jam;
    if (is_lora_mode()) {
      const uint8_t base = lr[0x0F];
      for (uint16_t i = 0; i < len; i++)
        lfifo[(uint8_t) (base + i)] = data[i];
      lr[0x10] = base;
      rx_len = len;
      const int off = freq_hz() > 700000000 ? 157 : 164;
      raw_rssi = (uint8_t) std::lround(rssi + off);
      raw_snr = (int8_t) std::lround(snr * 4);
      irq |= 0x40 | 0x10 | (crc_error ? 0x20 : 0);
      if (crc_error)
        rx_crc++;
      else
        rx_ok++;
      last_rx_len = len;
    } else {
      const bool variable = fsk[0x30] & 0x80;
      if (crc_error && crc_on()) {
        rx_crc++;  // the chip drops it and restarts RX
        sync_hold = false;
      } else if (variable ? len > fsk[0x32] : (fsk_payload_len() != 0 && len != fsk_payload_len())) {
        rx_too_long++;  // fixed length: the chip does not hand over a packet of another length as sent
        sync_hold = false;
      } else {
        ffifo_clear();
        if (variable)
          ffifo_push(len);
        for (uint16_t i = 0; i < len; i++)
          ffifo_push(crc_error ? data[i] ^ 0x5A : data[i]);
        payload_ready = true;
        sync_hold = true;
        rx_ok++;
        last_rx_len = len;
      }
    }
    update_dio_locked();
  }

  void tx_done_locked() override {
    if (!tx_active || mode() != 3)
      return;
    tx_active = false;
    if (is_lora_mode()) {
      irq |= 0x08;
      opmode = (opmode & ~7) | 1;
    } else {
      packet_sent = true;
    }
    update_dio_locked();
  }

  void reset_locked() {
    AIR.abort_tx_locked(this);
    AIR.left_rx_locked(this);  // a reset mid-packet loses the packet
    memset(fsk, 0, sizeof(fsk));
    memset(lr, 0, sizeof(lr));
    opmode = 0x09;
    irq = 0;
    fhead = fcount = 0;
    payload_ready = packet_sent = tx_active = sync_hold = false;
    overrun = streaming = ssynced = false;
    update_dio_locked();
  }

  void start_tx_locked_() {
    uint8_t buf[256];
    uint16_t n = 0;
    if (is_lora_mode()) {
      const uint8_t base = lr[0x0E];
      const uint8_t len = lr[0x22];
      for (uint16_t i = 0; i < len; i++)
        buf[n++] = lfifo[(uint8_t) (base + i)];
    } else {
      uint8_t len = (fsk[0x30] & 0x80) ? ffifo_pop() : fsk[0x32];
      for (uint16_t i = 0; i < len; i++)
        buf[n++] = ffifo_pop();
      if (fcount == 0)
        payload_ready = false;
    }
    tx_active = true;
    start_tx_locked(this, buf, n);
  }

  void write_mode_locked(uint8_t v) {
    const uint8_t prev = mode(), nm = v & 7;
    if (prev == 3 && tx_active && nm != 1 && nm != 0 && nm != 3)
      return;  // still sending: only standby or sleep stop it
    const uint8_t lrbit = prev == 0 ? (v & 0x80) : (opmode & 0x80);
    opmode = lrbit | (v & 0x78) | nm;
    if (prev == 5 && nm != 5) {
      AIR.left_rx_locked(this);
      if (ssynced) {
        ssynced = false;
        stream_lost_sync++;
        refresh_signal_locked();
      }
    }
    if (prev == 3 && nm != 3) {
      if (tx_active) {
        tx_active = false;
        AIR.abort_tx_locked(this);
      }
      packet_sent = false;
    }
    if (nm == 0 || (nm == 5 && prev != 5 && !is_lora_mode() && !unlimited_fmt()))
      ffifo_clear();
    if (nm == 3 && prev != 3)
      start_tx_locked_();
    update_dio_locked();
  }

  uint8_t read_locked(uint8_t a) {
    if (a == 0x00) {
      if (is_lora_mode())
        return lfifo[lr[0x0D]++];
      uint8_t v = ffifo_pop();
      if (fcount == 0) {
        payload_ready = false;
        sync_hold = false;
      }
      update_dio_locked();
      return v;
    }
    if (a == 0x01)
      return opmode;
    if (a == 0x42) {
      reset_locked();
      return 0x12;
    }
    if (is_lora_mode()) {
      switch (a) {
        case 0x12:
          return irq;
        case 0x13:
          return rx_len;
        case 0x18:
          return signal ? 0x0B : 0x00;  // signal detected, synchronized, header valid
        case 0x19:
          return (uint8_t) raw_snr;
        case 0x1A:
          return raw_rssi;
        default:
          break;
      }
    } else {
      if (a == 0x3E)
        return 0x80 | ((signal || sync_hold) ? 0x03 : 0x00);
      if (a == 0x3F)
        return (payload_ready ? 0x04 : 0) | (packet_sent ? 0x08 : 0) | (fcount == 0 ? 0x40 : 0) |
               (fcount == 64 ? 0x80 : 0) | (fcount > fifo_thresh() ? 0x20 : 0) | (overrun ? 0x10 : 0);
      if (a == 0x11)  // RegRssiValue: the packet's level while one is heard or held, else a -115 dBm floor
        return (signal || sync_hold || ssynced) ? (uint8_t) std::lround(-rssi * 2) : 230;
      if (a == 0x3B)
        return fsk[0x3B] & ~0x20;
    }
    return *bank(a);
  }

  void write_locked(uint8_t a, uint8_t v) {
    if (a == 0x00) {
      if (is_lora_mode())
        lfifo[lr[0x0D]++] = v;
      else
        ffifo_push(v);
      return;
    }
    if (a == 0x01) {
      write_mode_locked(v);
      return;
    }
    if (is_lora_mode() && a == 0x12) {
      irq &= ~v;
      return;
    }
    if (!is_lora_mode() && a == 0x3F) {
      if (v & 0x10) {  // clears FifoOverrun and the FIFO
        overrun = false;
        fhead = fcount = 0;
        update_dio_locked();
      }
      return;
    }
    *bank(a) = v;
  }

  // Burst access: the address auto-increments, except on the FIFO (register 0)
  uint8_t burst_reg(uint16_t p) const {
    const uint8_t a = addr & 0x7F;
    return a == 0 ? 0 : (uint8_t) ((a + p - 1) & 0x7F);
  }
  uint8_t reply_locked(uint16_t p) override {
    if (p == 0 || (addr & 0x80))
      return 0;
    return read_locked(burst_reg(p));
  }
  void byte_locked(uint16_t p, uint8_t v) override {
    if (p == 0)
      addr = v;
    else if (addr & 0x80)
      write_locked(burst_reg(p), v);
  }
  void end_locked() override {
    last_spi_us = now_us();
    update_dio_locked();
  }
};

// ---------------------------------------------------------------- SX126x
struct Sx126x : Radio, AirChip {
  uint8_t buf[256]{};
  uint8_t cmd[264]{};
  uint16_t ncmd{0};
  uint8_t pkt_type{0}, mode{1};  // 0 sleep, 1 standby, 3 tx, 4 rx
  uint16_t irq{0}, irq_mask{0}, dio1_mask{0};
  uint8_t sf{7}, bw{4}, cr{1}, ldro{0};
  uint16_t preamble{8};
  bool implicit{false}, crc{false}, fsk_var{true};
  uint8_t plen{0}, sync_bits{0};
  uint32_t bitrate{4800};
  uint8_t rx_len{0};
  bool signal{false};
  uint8_t pkt_rssi{0};
  int8_t pkt_snr{0};

  bool listening() override { return mode == 4; }
  bool lora() override { return pkt_type == 1; }
  bool crc_on() override { return crc; }
  uint32_t airtime_us(uint16_t len) override {
    if (pkt_type == 1) {
      uint32_t hz;
      switch (bw) {
        case 0x00:
          hz = 7810;
          break;
        case 0x08:
          hz = 10420;
          break;
        case 0x01:
          hz = 15630;
          break;
        case 0x09:
          hz = 20830;
          break;
        case 0x02:
          hz = 31250;
          break;
        case 0x0A:
          hz = 41670;
          break;
        case 0x03:
          hz = 62500;
          break;
        case 0x05:
          hz = 250000;
          break;
        case 0x06:
          hz = 500000;
          break;
        default:
          hz = 125000;
          break;
      }
      return lora_airtime_us(sf, hz, cr, preamble, crc, implicit, ldro, len);
    }
    uint32_t bytes = preamble / 8 + sync_bits / 8 + (fsk_var ? 1 : 0) + len + (crc ? 2 : 0);
    return (uint32_t) ((uint64_t) bytes * 8 * 1000000 / std::max<uint32_t>(1, bitrate));
  }
  void raise_locked(uint16_t bits) { irq |= bits & irq_mask; }
  void show_signal_locked(bool on) override {
    signal = on;
    if (on)
      raise_locked(0x0004 | 0x0008 | 0x0010);  // preamble, sync word, header valid
    else
      irq &= ~(0x0004 | 0x0008 | 0x0010);
    update_dio_locked();
  }
  bool signal_visible() override { return signal; }
  void update_dio_locked() override { set_dio_locked((irq & dio1_mask) != 0); }
  bool unread_locked() override { return (irq & 0x0002) != 0; }
  void put_locked(const uint8_t *data, uint16_t len, bool crc_error) override {
    signal = jam;
    memcpy(buf, data, len);
    rx_len = len;
    pkt_rssi = (uint8_t) std::lround(-rssi * 2);
    pkt_snr = (int8_t) std::lround(snr * 4);
    raise_locked(0x0002 | (crc_error ? 0x0040 : 0));
    if (crc_error)
      rx_crc++;
    else
      rx_ok++;
    last_rx_len = len;
    update_dio_locked();
  }
  void tx_done_locked() override {
    if (mode != 3)
      return;
    mode = 1;
    raise_locked(0x0001);
    update_dio_locked();
  }
  void reset_locked() {
    AIR.abort_tx_locked(this);
    AIR.left_rx_locked(this);  // a reset mid-packet loses the packet
    mode = 1;
    irq = irq_mask = dio1_mask = 0;
    pkt_type = 0;
    update_dio_locked();
  }
  void set_mode_locked(uint8_t m) {
    if (mode == 4 && m != 4)
      AIR.left_rx_locked(this);
    if (mode == 3 && m != 3)
      AIR.abort_tx_locked(this);
    mode = m;
  }
  uint8_t reply_locked(uint16_t p) override {
    if (p == 0)
      return 0x22;
    const uint8_t op = cmd[0];
    switch (op) {
      case 0x1D: {  // ReadRegister: op, addr hi, addr lo, status, data
        if (p < 4)
          return 0x22;
        const uint16_t reg = ((cmd[1] << 8) | cmd[2]) + (p - 4);
        static const char VERSION[] = "SX1261 V2D 2D02";
        if (reg >= 0x0320 && reg < 0x0320 + 16)
          return (uint8_t) VERSION[reg - 0x0320];
        return 0;
      }
      case 0x1E:  // ReadBuffer: op, offset, status, data
        return p < 3 ? 0x22 : buf[(uint8_t) (cmd[1] + p - 3)];
      case 0x12:
        return p == 2 ? irq >> 8 : p == 3 ? irq & 0xFF : 0x22;
      case 0x13:
        return p == 2 ? rx_len : p == 3 ? 0 : 0x22;
      case 0x14:
        if (pkt_type == 1)
          return p == 2 ? pkt_rssi : p == 3 ? (uint8_t) pkt_snr : p == 4 ? pkt_rssi : 0x22;
        return p == 2 ? 0 : (p == 3 || p == 4) ? pkt_rssi : 0x22;
      default:
        return 0x22;
    }
  }
  void byte_locked(uint16_t p, uint8_t v) override {
    if (p < sizeof(cmd))
      cmd[p] = v;
    ncmd = p + 1;
  }
  void begin_locked() override { ncmd = 0; }
  void end_locked() override {
    const uint16_t n = ncmd;
    switch (cmd[0]) {
      case 0x80:
        set_mode_locked(1);
        break;
      case 0x84:
        set_mode_locked(0);
        break;
      case 0x82:
        set_mode_locked(4);
        break;
      case 0x83:
        if (mode != 3) {
          if (mode == 4)
            AIR.left_rx_locked(this);
          mode = 3;
          start_tx_locked(this, buf, plen);
        }
        break;
      case 0x8A:
        pkt_type = cmd[1];
        break;
      case 0x8B:
        if (pkt_type == 1) {
          sf = cmd[1];
          bw = cmd[2];
          cr = cmd[3];
          ldro = cmd[4];
        } else {
          uint32_t raw = (cmd[1] << 16) | (cmd[2] << 8) | cmd[3];
          bitrate = raw ? (uint32_t) (32ULL * 32000000ULL / raw) : 4800;
        }
        break;
      case 0x8C:
        preamble = (cmd[1] << 8) | cmd[2];
        if (pkt_type == 1) {
          implicit = cmd[3];
          plen = cmd[4];
          crc = cmd[5];
        } else {
          sync_bits = cmd[4];
          fsk_var = cmd[6];
          plen = cmd[7];
          crc = cmd[8] != 0x01;
        }
        break;
      case 0x08:
        irq_mask = (cmd[1] << 8) | cmd[2];
        dio1_mask = (cmd[3] << 8) | cmd[4];
        break;
      case 0x02:
        irq &= ~((cmd[1] << 8) | cmd[2]);
        break;
      case 0x0E:
        for (uint16_t i = 2; i < n; i++)
          buf[(uint8_t) (cmd[1] + i - 2)] = cmd[i];
        break;
      default:
        break;
    }
    last_spi_us = now_us();
    update_dio_locked();
  }
};

class Sx126xRst : public NopPin {
 public:
  Sx126x *m{nullptr};
  void digital_write(bool v) override {
    if (!v) {
      portENTER_CRITICAL(&MUX);
      m->reset_locked();
      portEXIT_CRITICAL(&MUX);
    }
  }
};

// ---------------------------------------------------------------- SX1231 / RFM69 (esphome#23170)
// Packet mode FSK/OOK register model: 66 byte FIFO shared by TX and RX (length byte in variable length mode), RegOpMode
// mode bits 4:2 (ModeReady at once), DIO0 by RegDioMapping1 bits 7:6 (TX 00 PacketSent; RX 00 CrcOk, 01 PayloadReady),
// IrqFlags1 SyncAddressMatch while a packet is on air and until the FIFO is read, IrqFlags2 FifoNotEmpty/PacketSent/
// PayloadReady/CrcOk, RegRssiValue = -2 * rssi, version 0x24 at 0x10. A CRC error is dropped by the chip
// (CrcAutoClearOff clear), a variable length packet longer than RegPayloadLength is dropped. Writing FifoOverrun
// empties the FIFO. Knobs: force_len_next (next delivered packet carries this length byte: 0 or > 64), timeout_flag
// (RxTimeout without sync, cleared by RestartRx), version.
struct Sx1231 : Radio, AirChip {
  static constexpr uint8_t FIFO_SIZE = 66;
  uint8_t reg[128]{};
  uint8_t fifo[FIFO_SIZE]{};
  uint8_t fhead{0}, fcount{0};
  uint8_t addr{0};
  bool payload_ready{false}, crc_ok{false}, packet_sent{false}, tx_active{false}, sync_hold{false}, signal{false};
  bool timeout_flag{false};
  uint8_t raw_rssi{0xFF};
  uint8_t version{0x24};
  int force_len_next{-1};
  uint32_t fifo_underflow{0}, fifo_overflow{0}, fifo_clears{0}, restarts{0}, resets{0}, phantom_tx{0};
  uint32_t bad_len_delivered{0}, tx_empty{0}, mode_writes{0};

  Sx1231() { reset_regs(); }
  void reset_regs() {
    memset(reg, 0, sizeof(reg));
    reg[0x01] = 0x04;
    reg[0x03] = 0x1A;
    reg[0x04] = 0x0B;
    reg[0x2C] = 0x00;
    reg[0x2D] = 0x03;
    reg[0x2E] = 0x98;
    reg[0x37] = 0x10;
    reg[0x38] = 0x40;
  }
  uint8_t mode() const { return (reg[0x01] >> 2) & 7; }
  bool variable() const { return (reg[0x37] & 0x80) != 0; }
  bool listening() override { return mode() == 4; }
  bool lora() override { return false; }
  bool crc_on() override { return (reg[0x37] & 0x10) != 0; }
  uint32_t airtime_us(uint16_t len) override {
    const uint32_t br = 32000000u / std::max<uint32_t>(1, (reg[0x03] << 8) | reg[0x04]);
    const uint32_t bytes = ((reg[0x2C] << 8) | reg[0x2D]) + ((reg[0x2E] & 0x80) ? ((reg[0x2E] >> 3) & 7) + 1 : 0) +
                           (variable() ? 1 : 0) + len + (crc_on() ? 2 : 0);
    return (uint32_t) ((uint64_t) bytes * 8 * 1000000 / br);
  }
  void show_signal_locked(bool on) override {
    signal = on;
    if (!on && !payload_ready)
      sync_hold = false;
  }
  bool signal_visible() override { return signal || sync_hold; }
  void update_dio_locked() override {
    const uint8_t map = reg[0x25] >> 6;
    bool lvl = false;
    if (mode() == 3)
      lvl = map == 0 && packet_sent;
    else if (mode() == 4)
      lvl = map == 1 ? payload_ready : map == 0 ? (payload_ready && crc_ok) : map == 2 ? signal_visible() : false;
    set_dio_locked(lvl);
  }
  void fifo_push(uint8_t v) {
    if (fcount < FIFO_SIZE) {
      fifo[(fhead + fcount) % FIFO_SIZE] = v;
      fcount++;
    } else {
      fifo_overflow++;
    }
  }
  uint8_t fifo_pop() {
    if (fcount == 0) {
      fifo_underflow++;
      return 0;
    }
    const uint8_t v = fifo[fhead];
    fhead = (fhead + 1) % FIFO_SIZE;
    fcount--;
    return v;
  }
  void fifo_clear() {
    fhead = fcount = 0;
    payload_ready = crc_ok = false;
    sync_hold = false;
  }
  bool unread_locked() override { return payload_ready; }
  void put_locked(const uint8_t *data, uint16_t len, bool crc_error) override {
    signal = jam;
    if (crc_error && crc_on() && (reg[0x37] & 0x08) == 0) {
      rx_crc++;  // the chip drops it and restarts RX
      sync_hold = false;
      update_dio_locked();
      return;
    }
    // Fixed length: the chip takes reg[0x38] bytes, so a packet of another length fails its CRC check
    if (force_len_next < 0 && !variable() && len != reg[0x38] && crc_on() && (reg[0x37] & 0x08) == 0) {
      rx_crc++;
      sync_hold = false;
      update_dio_locked();
      return;
    }
    if (force_len_next < 0 && variable() && len > reg[0x38]) {
      rx_too_long++;
      sync_hold = false;
      update_dio_locked();
      return;
    }
    fifo_clear();
    if (variable())
      fifo_push(force_len_next >= 0 ? (uint8_t) force_len_next : (uint8_t) len);
    for (uint16_t i = 0; i < len; i++)
      fifo_push(crc_error ? data[i] ^ 0x5A : data[i]);
    if (force_len_next >= 0) {
      bad_len_delivered++;
      force_len_next = -1;
    }
    raw_rssi = (uint8_t) std::lround(-rssi * 2);
    payload_ready = true;
    crc_ok = !crc_error;
    sync_hold = true;
    rx_ok++;
    last_rx_len = len;
    update_dio_locked();
  }
  void tx_done_locked() override {
    if (!tx_active || mode() != 3)
      return;
    tx_active = false;
    packet_sent = true;
    update_dio_locked();
  }
  void reset_locked() {
    AIR.abort_tx_locked(this);
    AIR.left_rx_locked(this);  // a reset mid-packet loses the packet
    reset_regs();
    fifo_clear();
    packet_sent = tx_active = false;
    timeout_flag = false;
    resets++;
    update_dio_locked();
  }
  void start_tx_locked_() {
    if (fcount == 0) {
      tx_empty++;  // TxStartCondition FifoNotEmpty: nothing to send
      return;
    }
    uint8_t buf[256];
    uint16_t n = 0;
    const uint8_t len = variable() ? fifo_pop() : reg[0x38];
    for (uint16_t i = 0; i < len; i++)
      buf[n++] = fifo_pop();
    tx_active = true;
    start_tx_locked(this, buf, n);
  }
  void write_mode_locked(uint8_t v) {
    mode_writes++;
    const uint8_t prev = mode();
    reg[0x01] = v;
    const uint8_t nm = mode();
    if (prev == 4 && nm != 4) {
      AIR.left_rx_locked(this);
      sync_hold = false;
    }
    if (prev == 3 && nm != 3) {
      if (tx_active) {
        tx_active = false;
        AIR.abort_tx_locked(this);
      }
      packet_sent = false;
    }
    if (nm == 0 || (nm == 4 && prev != 4)) {
      fifo_clear();
      timeout_flag = false;
    }
    if (nm == 3 && prev != 3)
      start_tx_locked_();
    update_dio_locked();
  }
  uint8_t read_locked(uint8_t a) {
    switch (a) {
      case 0x00: {
        const uint8_t v = fifo_pop();
        if (fcount == 0)
          fifo_clear();
        return v;
      }
      case 0x10:
        return version;
      case 0x24:
        return raw_rssi;
      case 0x27:
        return 0x80 | (mode() == 4 ? 0x40 : 0) | (mode() == 3 ? 0x20 : 0) | (mode() >= 2 ? 0x10 : 0) |
               (timeout_flag && listening() ? 0x04 : 0) | (listening() && signal_visible() ? 0x01 : 0);
      case 0x28:
        return (fcount >= FIFO_SIZE ? 0x80 : 0) | (fcount ? 0x40 : 0) | (packet_sent ? 0x08 : 0) |
               (payload_ready ? 0x04 : 0) | (payload_ready && crc_ok ? 0x02 : 0);
      default:
        return reg[a & 0x7F];
    }
  }
  void write_locked(uint8_t a, uint8_t v) {
    switch (a) {
      case 0x00:
        fifo_push(v);
        return;
      case 0x01:
        write_mode_locked(v);
        return;
      case 0x10:
      case 0x24:
      case 0x27:
        return;
      case 0x28:
        if (v & 0x10) {
          fifo_clears++;
          fifo_clear();
        }
        return;
      case 0x3D:
        reg[a] = v & ~0x04;
        if (v & 0x04) {
          restarts++;
          timeout_flag = false;
          sync_hold = false;
        }
        return;
      default:
        reg[a & 0x7F] = v;
    }
  }
  uint8_t burst_reg(uint16_t p) const {
    const uint8_t a = addr & 0x7F;
    return a == 0 ? 0 : (uint8_t) ((a + p - 1) & 0x7F);
  }
  uint8_t reply_locked(uint16_t p) override {
    if (p == 0 || (addr & 0x80))
      return 0;
    return read_locked(burst_reg(p));
  }
  void byte_locked(uint16_t p, uint8_t v) override {
    if (p == 0)
      addr = v;
    else if (addr & 0x80)
      write_locked(burst_reg(p), v);
  }
  void end_locked() override {
    last_spi_us = now_us();
    update_dio_locked();
  }
};

// Reset is active high on the SX1231
class Sx1231Rst : public NopPin {
 public:
  Sx1231 *m{nullptr};
  void digital_write(bool v) override {
    if (v) {
      portENTER_CRITICAL(&MUX);
      m->reset_locked();
      portEXIT_CRITICAL(&MUX);
    }
  }
};

// A send by the model alone (no driver): the radio stays in RX in the model and its driver never knows. Stands in
// for the async send the SX1231 driver does not have, so the other radio's listen before talk sees a busy channel.
inline bool phantom_send(Sx1231 *m, const uint8_t *d, uint16_t n) {
  portENTER_CRITICAL(&MUX);
  const bool ok = !m->on_air;
  if (ok) {
    m->phantom_tx++;
    start_tx_locked(m, d, n);
  }
  portEXIT_CRITICAL(&MUX);
  return ok;
}

inline void log_sx1231(const char *label, Sx1231 *m) {
  ESP_LOGI(TAG,
           "SX1231 %s %s mode=%u fifo=%u underflow=%u overflow=%u clears=%u restarts=%u resets=%u phantom=%u "
           "bad_len_delivered=%u tx_empty=%u mode_writes=%u",
           label, m->name, m->mode(), m->fcount, (unsigned) m->fifo_underflow, (unsigned) m->fifo_overflow,
           (unsigned) m->fifo_clears, (unsigned) m->restarts, (unsigned) m->resets, (unsigned) m->phantom_tx,
           (unsigned) m->bad_len_delivered, (unsigned) m->tx_empty, (unsigned) m->mode_writes);
}

// ---------------------------------------------------------------- install helpers
inline void start_air() {
  if (AIR.timer != nullptr)
    return;
  esp_timer_create_args_t args{};
  args.callback = air_tick;
  args.name = "sxair";
  ESP_ERROR_CHECK(esp_timer_create(&args, &AIR.timer));
  ESP_ERROR_CHECK(esp_timer_start_periodic(AIR.timer, 1000));
}

inline void add_radio(Radio *r, const char *name, int dio_gpio) {
  if (AIR.n >= (int) (sizeof(AIR.r) / sizeof(AIR.r[0]))) {
    ESP_LOGE(TAG, "too many radios");
    abort();  // a half-installed radio would only show up as misses
  }
  r->name = name;
  r->dio_gpio = dio_gpio;
  r->index = AIR.n;
  AIR.r[AIR.n++] = r;
}

// on_boot priority 1100: before the SPI buses' setup
template<typename R>
inline void install_sx127x(spi::SPIComponent *bus, R *radio, Sx127x *m, PinSet *p, const char *name, int dio_gpio) {
  p->bind(m);
  bus->set_clk(&p->clk);
  bus->set_mosi(&p->mosi);
  bus->set_miso(&p->miso);
  radio->set_cs_pin(&p->cs);
  radio->set_rst_pin(&p->rst);
  add_radio(m, name, dio_gpio);
  start_air();
}

template<typename R>
inline void install_sx126x(spi::SPIComponent *bus, R *radio, Sx126x *m, PinSet *p, Sx126xRst *rst, const char *name,
                           int dio_gpio) {
  p->bind(m);
  rst->m = m;
  bus->set_clk(&p->clk);
  bus->set_mosi(&p->mosi);
  bus->set_miso(&p->miso);
  radio->set_cs_pin(&p->cs);
  radio->set_rst_pin(rst);
  radio->set_busy_pin(&p->busy);
  add_radio(m, name, dio_gpio);
  start_air();
}

template<typename R>
inline void install_sx1231(spi::SPIComponent *bus, R *radio, Sx1231 *m, PinSet *p, Sx1231Rst *rst, const char *name,
                           int dio_gpio) {
  p->bind(m);
  rst->m = m;
  bus->set_clk(&p->clk);
  bus->set_mosi(&p->mosi);
  bus->set_miso(&p->miso);
  radio->set_cs_pin(&p->cs);
  radio->set_rst_pin(rst);
  add_radio(m, name, dio_gpio);
  start_air();
}

// After the radios' setup: the interrupt pads become outputs the models drive
inline void late_pins() {
  for (int i = 0; i < AIR.n; i++) {
    if (AIR.r[i]->dio_gpio >= 0)
      ESP_ERROR_CHECK(gpio_set_direction((gpio_num_t) AIR.r[i]->dio_gpio, GPIO_MODE_INPUT_OUTPUT));
    if (AIR.r[i]->dio1_gpio >= 0)
      ESP_ERROR_CHECK(gpio_set_direction((gpio_num_t) AIR.r[i]->dio1_gpio, GPIO_MODE_INPUT_OUTPUT));
    portENTER_CRITICAL(&MUX);
    AIR.r[i]->drive = AIR.r[i]->dio_gpio >= 0;
    AIR.r[i]->dio1_drive = AIR.r[i]->dio1_gpio >= 0;
    AIR.r[i]->update_dio_locked();
    portEXIT_CRITICAL(&MUX);
  }
}

// Long packet streams (#18547): every 100 us, push the bytes each streaming SX127x is due by now
static Sx127x *STREAMERS[8]{};
static int NSTREAM = 0;
static esp_timer_handle_t STREAM_TIMER = nullptr;
inline void stream_tick(void *) {
  portENTER_CRITICAL(&MUX);
  const uint32_t t = now_us();
  for (int i = 0; i < NSTREAM; i++)
    STREAMERS[i]->stream_tick_locked(t);
  portEXIT_CRITICAL(&MUX);
}
inline void add_streamer(Sx127x *m, int dio1_gpio) {
  if (NSTREAM >= 8) {
    ESP_LOGE(TAG, "too many streamers, %s", m->name);
    abort();
  }
  portENTER_CRITICAL(&MUX);
  m->dio1_gpio = dio1_gpio;
  STREAMERS[NSTREAM] = m;
  NSTREAM++;
  portEXIT_CRITICAL(&MUX);
  if (STREAM_TIMER == nullptr) {
    esp_timer_create_args_t args{};
    args.callback = stream_tick;
    args.name = "sxstream";
    ESP_ERROR_CHECK(esp_timer_create(&args, &STREAM_TIMER));
    ESP_ERROR_CHECK(esp_timer_start_periodic(STREAM_TIMER, 100));
  }
}
// One packet on air towards this receiver only; cut > 0 stops the sender after that many bytes
inline void stream(Sx127x *m, const uint8_t *d, uint16_t len, uint16_t cut = 0) {
  if (len > sizeof(m->sdata)) {
    ESP_LOGE(TAG, "stream of %u bytes is longer than the model buffer, %s", (unsigned) len, m->name);
    abort();  // a cut packet would look like a driver bug
  }
  portENTER_CRITICAL(&MUX);
  m->stream_start_locked(d, len, cut);
  portEXIT_CRITICAL(&MUX);
}
// A short packet handed to the receiver at once (PayloadReady or RxDone), as the air does at the end of the airtime
inline void deliver(Radio *r, const uint8_t *d, uint16_t len) {
  portENTER_CRITICAL(&MUX);
  if (r->listening())  // a radio not in RX hears nothing
    r->deliver_locked(d, len, false);
  portEXIT_CRITICAL(&MUX);
}

inline void jam(Radio *r, uint32_t ms) {
  portENTER_CRITICAL(&MUX);
  r->jam = ms != 0;
  r->jam_until_us = (ms == 0 || ms == UINT32_MAX) ? 0 : now_us() + ms * 1000;
  r->refresh_signal_locked();
  portEXIT_CRITICAL(&MUX);
}
inline void unjam(Radio *r) {
  portENTER_CRITICAL(&MUX);
  r->jam = false;
  r->refresh_signal_locked();
  portEXIT_CRITICAL(&MUX);
}

inline void log_radio(const char *label, Radio *r) {
  ESP_LOGI(
      TAG,
      "AIR %s %s tx=%u last_tx_len=%u last_air=%uus rx_ok=%u rx_crc=%u rx_coll=%u rx_left=%u rx_too_long=%u "
      "tx_over_signal=%u tx_aborted=%u on_air=%d listening=%d signal=%d dio=%d held=%u held_full=%u | dropped=%u "
      "corrupted=%u collisions=%u | last over-signal send at %ums, signal %uus old, from %d, jam %d | fifo_over=%u "
      "fifo_under=%u",
      label, r->name, (unsigned) r->tx, r->last_tx_len, (unsigned) r->last_tx_air_us, (unsigned) r->rx_ok,
      (unsigned) r->rx_crc, (unsigned) r->rx_collision, (unsigned) r->rx_left, (unsigned) r->rx_too_long,
      (unsigned) r->tx_over_signal, (unsigned) r->tx_aborted, r->on_air, r->listening(), r->signal_visible(), r->dio,
      (unsigned) r->queued, (unsigned) r->queue_full, (unsigned) AIR.dropped, (unsigned) AIR.corrupted,
      (unsigned) AIR.collisions, (unsigned) r->over_ms, (unsigned) r->over_signal_age_us, r->over_from, r->over_jam,
      (unsigned) r->fifo_over, (unsigned) r->fifo_under);
}
}  // namespace sxair
