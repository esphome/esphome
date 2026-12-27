#pragma once
// Generic fake SPI register chips with a per chip select window recorder (#23539).
// Each fake chip is a 256 byte register file. A decoder turns the header byte(s) into a start index and a read/write
// flag; data bytes then go to consecutive registers (auto-increment, optional). Chips are fed either by
//  - software bus (default): fake CLK/MOSI/MISO on the bus and a fake CS per device, swapped in at on_boot 1100
//    before any setup, or
//  - SPIREC_HW (ESP-IDF): the real hardware bus. A tee delegate per device (installed at on_boot 999, after the bus
//    and before the devices) passes every call to the real SPIDelegateHw unchanged, feeds the chip model and answers
//    reads from it. SPI3 as a slave sniffer (CLK/MOSI pads and the device's CS pad routed in through the GPIO matrix)
//    captures each chip select window from the wire (up to 64 bytes), recorded as a "W" line.
// Records: "REC CASE <chip> <phase>", "REC T <mosi> / <miso> [xN]" (identical consecutive windows folded; a
// read_array's MOSI bytes are unknown and recorded as 00), HW only "REC K <delegate calls>" and "REC W <wire bytes>",
// then "REC REGS", "REC END". Long lines go on as "REC +". Sensor states as "REC S <name> <float bits>".
#include <cinttypes>
#include <cstring>
#include <string>
#include <vector>
#include "esphome/components/spi/spi.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_ESP_IDF
#include <soc/soc_caps.h>
#endif
#if defined(SPIREC_HW) && defined(USE_ESP_IDF) && SOC_SPI_PERIPH_NUM > 2  // the sniffer needs SPI3
#define SPIREC_SNIFF
#endif
#ifdef SPIREC_SNIFF
#include <driver/gpio.h>
#include "driver/spi_slave.h"
#include "esp_rom_gpio.h"
#include "soc/spi_periph.h"
#endif

namespace spirec {
using namespace esphome;
static const char *const TAG = "rec";

static bool STOPPED = false;  // set after the last dump so the log stops growing

struct Window {
  std::vector<uint8_t> mosi, miso, wire;
  std::string kinds;
  int wire_bits{-2};
  uint32_t n{1};  // identical consecutive windows folded at record time
  bool operator==(const Window &o) const {
    return mosi == o.mosi && miso == o.miso && kinds == o.kinds && wire == o.wire && wire_bits == o.wire_bits;
  }
};

enum Proto : uint8_t { P_ADDR, P_MCP23S, P_MCP2515, P_ST25R, P_ADE };

struct Chip;
using Decode = int (*)(uint8_t v, bool &write);  // header byte to start index
using Hook = uint8_t (*)(Chip &, int idx, uint8_t value);

struct Chip {
  const char *name{""};
  Proto proto{P_ADDR};
  Decode decode{nullptr};
  Hook hook{nullptr};
  bool autoinc{true};
  uint8_t regs[256]{};
  bool rx_pending{false};    // MCP2515: a frame waits in RXB0; SX127x: DIO0 high
  bool passthru{false};      // real chip behind the tee: keep its replies, only record
  int fixed{-1};             // register index that does not auto-increment (SX127x FIFO)
  std::vector<uint8_t> rxq;  // bytes the fixed register returns on reads
  size_t rxi{0};
  Window cur;
  std::vector<Window> log;
  int idx{0};
  bool write{false};
  uint8_t cmd{0}, bm_mask{0}, ade_hi{0};
  bool hdr_done{false}, space_b{false};
  uint16_t pos{0};
  uint32_t windows{0}, bytes{0}, dropped{0};  // dropped: distinct windows past the log cap

  uint8_t read_at_(int i) {
    i &= 0xFF;
    if (i == fixed && rxi < rxq.size())
      return rxq[rxi++];
    return hook ? hook(*this, i, regs[i]) : regs[i];
  }
  // reply to the byte at pos (called before byte() for that position)
  uint8_t reply() {
    switch (proto) {
      case P_ADDR:
        return (pos == 0 || write) ? 0 : read_at_(idx);
      case P_MCP23S:
        return (pos < 2 || write) ? 0 : read_at_(idx);
      case P_ADE:
        return (pos < 3 || write) ? 0 : read_at_(idx);
      case P_ST25R:
        return (pos == 0 || !hdr_done || write) ? 0 : read_at_(idx);
      case P_MCP2515:
        if (pos == 0)
          return 0;
        if (cmd == 0xA0 || cmd == 0xB0)  // READ STATUS / RX STATUS, repeated
          return rx_pending ? 0x01 : 0x00;
        if ((cmd == 0x03 && pos >= 2) || ((cmd & 0xF9) == 0x90))
          return read_at_(idx);
        return 0;
    }
    return 0;
  }
  void store_(uint8_t v) {
    regs[idx & 0xFF] = v;
    if (autoinc && idx != fixed)
      idx++;
  }
  // a data byte after the header: store it on a write, then auto-increment
  void data_(uint8_t v) {
    if (write)
      regs[idx & 0xFF] = v;
    if (autoinc && idx != fixed)
      idx++;
  }
  void byte(uint8_t v, uint8_t miso) {
    cur.mosi.push_back(v);
    cur.miso.push_back(miso);
    bytes++;
    const uint16_t p = pos++;
    switch (proto) {
      case P_ADDR:
        if (p == 0) {
          idx = decode(v, write);
          return;
        }
        data_(v);
        return;
      case P_MCP23S:
        if (p == 0) {
          write = !(v & 1);
          return;
        }
        if (p == 1) {
          idx = v;
          return;
        }
        data_(v);
        return;
      case P_ADE:
        if (p == 0) {
          ade_hi = v;
          return;
        }
        if (p == 1) {
          idx = ((ade_hi << 8 | v) * 5) & 0xFF;
          return;
        }
        if (p == 2) {
          write = !(v & 0x80);
          return;
        }
        data_(v);
        return;
      case P_ST25R:
        if (!hdr_done) {
          if (v == 0xFB) {
            space_b = true;
            return;
          }
          hdr_done = true;
          if ((v & 0xC0) == 0xC0) {  // direct command
            write = true;
            idx = 0xC0;
            autoinc = false;
          } else if (v == 0x80 || v == 0x9F) {  // FIFO load / read
            write = v == 0x80;
            idx = 0x80;
            autoinc = false;
          } else {
            write = !(v & 0x40);
            idx = (v & 0x3F) + (space_b ? 0x40 : 0);
            autoinc = true;
          }
          return;
        }
        data_(v);
        return;
      case P_MCP2515:
        if (p == 0) {
          cmd = v;
          if (v == 0xC0) {  // RESET: configuration mode
            regs[0x0F] = 0x87;
            regs[0x0E] = 0x80;
          } else if ((v & 0xF9) == 0x90) {  // READ RX BUFFER
            static constexpr uint8_t RX[4] = {0x61, 0x66, 0x71, 0x76};
            idx = RX[(v >> 1) & 3];
          } else if ((v & 0xF8) == 0x40) {  // LOAD TX BUFFER
            static constexpr uint8_t TX[6] = {0x31, 0x36, 0x41, 0x46, 0x51, 0x56};
            idx = TX[(v & 7) % 6];
          }
          return;
        }
        if (cmd == 0x02 || cmd == 0x03) {
          if (p == 1) {
            idx = v;
            return;
          }
          if (cmd == 0x02)
            store_(v);
          else
            idx++;
          return;
        }
        if (cmd == 0x05) {  // BIT MODIFY reg, mask, data
          if (p == 1)
            idx = v;
          else if (p == 2)
            bm_mask = v;
          else if (p == 3) {
            regs[idx] = (regs[idx] & ~bm_mask) | (v & bm_mask);
            if (idx == 0x2C && !(regs[idx] & 0x01))
              rx_pending = false;
          }
          return;
        }
        if ((cmd & 0xF9) == 0x90) {
          idx++;
          return;
        }
        if ((cmd & 0xF8) == 0x40)
          store_(v);
        return;
    }
  }
  void begin() {
    cur = Window{};
    pos = 0;
    write = false;
    hdr_done = false;
    space_b = false;
  }
  void end() {
    if (STOPPED)
      return;
    if (proto == P_MCP2515 && (cmd & 0xF9) == 0x90)
      rx_pending = false;  // reading the RX buffer with the 0x90 command clears RX0IF
    windows++;
    if (!log.empty() && log.back() == cur)
      log.back().n++;
#ifdef USE_ESP8266
    else if (log.size() < 120)
#else
    else if (log.size() < 600)
#endif
      log.push_back(cur);
    else
      dropped++;
  }
};

static constexpr int MAX_CHIPS = 20;
static Chip CHIPS[MAX_CHIPS];
static int NCHIPS = 0;
static int ACTIVE = -1;

// ---------------------------------------------------------------- decoders
static int dec_read_bit7(uint8_t v, bool &w) {  // Bosch, ST, TDK, RC522-style: bit 7 set reads
  w = !(v & 0x80);
  return v & 0x7F;
}
static int dec_write_bit7(uint8_t v, bool &w) {  // Maxim, Semtech: bit 7 set writes
  w = v & 0x80;
  return v & 0x7F;
}
static int dec_ens160(uint8_t v, bool &w) {  // address << 1, bit 0 set reads
  w = !(v & 1);
  return v >> 1;
}
static int dec_ina(uint8_t v, bool &w) {  // address << 2, bit 0 set reads; 4 bytes per register in the model
  w = !(v & 1);
  return (v >> 2) * 4;
}
static int dec_as3935(uint8_t v, bool &w) {  // bits 7:6 = 01 reads, 00 writes
  w = (v & 0xC0) == 0;
  return v & 0x3F;
}
static uint8_t CC_STROBE = 0x36;
static int dec_cc1101(uint8_t v, bool &w) {  // bit 7 reads, bit 6 burst; 0x30-0x3D with burst read status registers
  w = !(v & 0x80);
  const uint8_t a = v & 0x3F;
  if (a >= 0x30 && a <= 0x3D) {
    if (!w && (v & 0x40))
      return 0x80 + a;
    if (w)
      CC_STROBE = a;
  }
  return a;
}
static int dec_rc522(uint8_t v, bool &w) {  // bit 7 set reads, address in bits 6:1
  w = !(v & 0x80);
  return (v >> 1) & 0x3F;
}

// ---------------------------------------------------------------- software bus
class NopPin : public GPIOPin {
 public:
  void setup() override {}
  void pin_mode(gpio::Flags) override {}
  gpio::Flags get_flags() const override { return gpio::FLAG_NONE; }
  bool digital_read() override { return false; }
  void digital_write(bool) override {}
  size_t dump_summary(char *b, size_t n) const override { return snprintf(b, n, "fake"); }
};
static bool MOSI_LEVEL = false;
static uint8_t BIT = 0, IN = 0, OUT = 0;
class MosiPin : public NopPin {
 public:
  void digital_write(bool v) override { MOSI_LEVEL = v; }
};
class CsPin : public NopPin {
 public:
  explicit CsPin(int idx) : idx_(idx) {}
  void digital_write(bool high) override {
    if (!high) {
      ACTIVE = this->idx_;
      CHIPS[this->idx_].begin();
      BIT = IN = 0;
    } else if (ACTIVE == this->idx_) {
      CHIPS[this->idx_].end();
      ACTIVE = -1;
    }
  }

 protected:
  int idx_;
};
class MisoPin : public NopPin {
 public:
  bool digital_read() override {
    if (ACTIVE < 0)
      return false;
    Chip &c = CHIPS[ACTIVE];
    if (BIT == 0)
      OUT = c.reply();
    const bool b = (OUT >> (7 - BIT)) & 1;
    IN = (IN << 1) | (MOSI_LEVEL ? 1 : 0);
    if (++BIT == 8) {
      c.byte(IN, OUT);
      BIT = 0;
      IN = 0;
    }
    return b;
  }
};
static NopPin CLK;
static MosiPin MOSI;
static MisoPin MISO;

inline Chip &add_chip(const char *name, Proto proto, Decode decode, Hook hook, bool autoinc = true) {
  Chip &c = CHIPS[NCHIPS++];
  c.name = name;
  c.proto = proto;
  c.decode = decode;
  c.hook = hook;
  c.autoinc = autoinc;
  for (int i = 0; i < 256; i++)
    c.regs[i] = (uint8_t) (i * 37 + 11);
  return c;
}

// on_boot 1100: before the bus and the devices set up
inline void install_bus_sw(spi::SPIComponent *bus) {
  bus->set_clk(&CLK);
  bus->set_mosi(&MOSI);
  bus->set_miso(&MISO);
}
template<typename T> void attach_sw(T *dev, int idx) { dev->set_cs_pin(new CsPin(idx)); }

// ---------------------------------------------------------------- hardware bus
#ifdef SPIREC_HW
template<typename T, typename T::type M> struct Rob {
  friend typename T::type get(T) { return M; }
};
struct DelegateTag {
  using type = spi::SPIDelegate *spi::SPIClient::*;
  friend type get(DelegateTag);
};
template struct Rob<DelegateTag, &spi::SPIClient::delegate_>;
struct CsTag {
  using type = GPIOPin *spi::SPIClient::*;
  friend type get(CsTag);
};
template struct Rob<CsTag, &spi::SPIClient::cs_>;
struct ModeTag {
  using type = spi::SPIMode spi::SPIClient::*;
  friend type get(ModeTag);
};
template struct Rob<ModeTag, &spi::SPIClient::mode_>;
struct ReleaseTag {
  using type = bool spi::SPIClient::*;
  friend type get(ReleaseTag);
};
template struct Rob<ReleaseTag, &spi::SPIClient::release_device_>;
struct WriteOnlyTag {
  using type = bool spi::SPIClient::*;
  friend type get(WriteOnlyTag);
};
template struct Rob<WriteOnlyTag, &spi::SPIClient::write_only_>;

#ifdef SPIREC_SNIFF
static constexpr int SCS = 14;  // nominal slave CS, a spare pad held high
static constexpr size_t SNIFF = 64;
static WORD_ALIGNED_ATTR uint8_t s_rx[SNIFF];
static WORD_ALIGNED_ATTR uint8_t s_tx[SNIFF];
static int CLK_PAD = 18, MOSI_PAD = 23;
static int SLAVE_MODE = -1;

inline void slave_init(int mode) {  // mode | 4 = LSB first
  if (SLAVE_MODE == mode)
    return;
  if (SLAVE_MODE >= 0)
    spi_slave_free(SPI3_HOST);
  spi_bus_config_t b{};
  b.mosi_io_num = -1;
  b.miso_io_num = -1;
  b.sclk_io_num = -1;
  b.quadwp_io_num = -1;
  b.quadhd_io_num = -1;
  b.max_transfer_sz = SNIFF;
  spi_slave_interface_config_t s{};
  s.mode = mode & 3;
  s.flags = (mode & 4) ? (SPI_SLAVE_TXBIT_LSBFIRST | SPI_SLAVE_RXBIT_LSBFIRST) : 0;
  s.spics_io_num = SCS;
  s.queue_size = 1;
  ESP_ERROR_CHECK(spi_slave_initialize(SPI3_HOST, &b, &s, SPI_DMA_DISABLED));
  gpio_set_direction((gpio_num_t) SCS, GPIO_MODE_INPUT_OUTPUT);
  gpio_set_level((gpio_num_t) SCS, 1);
  gpio_input_enable((gpio_num_t) CLK_PAD);
  gpio_input_enable((gpio_num_t) MOSI_PAD);
  esp_rom_gpio_connect_in_signal(CLK_PAD, spi_periph_signal[SPI3_HOST].spiclk_in, false);
  esp_rom_gpio_connect_in_signal(MOSI_PAD, spi_periph_signal[SPI3_HOST].spid_in, false);
  SLAVE_MODE = mode;
}
static uint32_t WIRE_OK = 0, WIRE_BAD = 0, WIRE_LONG = 0, WIRE_FAIL = 0;
static bool SNIFF_DEAD = false;  // a missed capture could not be flushed: stop sniffing
#endif

class Tee : public spi::SPIDelegate {
 public:
  Tee(spi::SPIDelegate *hw, int idx, int cs_pad, int mode) : hw_(hw), idx_(idx), cs_pad_(cs_pad), mode_(mode) {}
  void begin_transaction() override {
#ifdef SPIREC_SNIFF
    this->queued_ = false;
    this->unknown_ = 0;
    if (!SNIFF_DEAD) {
      slave_init(this->mode_);
      memset(s_rx, 0, sizeof(s_rx));
      auto &t = this->t_;
      t = {};
      t.length = SNIFF * 8;
      t.tx_buffer = s_tx;
      t.rx_buffer = s_rx;
      this->queued_ = spi_slave_queue_trans(SPI3_HOST, &t, pdMS_TO_TICKS(100)) == ESP_OK;
      esp_rom_delay_us(300);
      gpio_input_enable((gpio_num_t) this->cs_pad_);
      esp_rom_gpio_connect_in_signal(this->cs_pad_, spi_periph_signal[SPI3_HOST].spics_in, false);
    }
#endif
    CHIPS[this->idx_].begin();
    this->hw_->begin_transaction();
  }
  void end_transaction() override {
    this->hw_->end_transaction();
    Chip &c = CHIPS[this->idx_];
#ifdef SPIREC_SNIFF
    spi_slave_transaction_t *r;
    int bits = -1;
    if (this->queued_ && spi_slave_get_trans_result(SPI3_HOST, &r, pdMS_TO_TICKS(200)) == ESP_OK)
      bits = r->trans_len;
    esp_rom_gpio_connect_in_signal(SCS, spi_periph_signal[SPI3_HOST].spics_in, false);
    if (this->queued_ && bits < 0) {  // the slave still owns the descriptor: pulse the nominal CS to finish it
      gpio_set_level((gpio_num_t) SCS, 0);
      esp_rom_delay_us(20);
      gpio_set_level((gpio_num_t) SCS, 1);
      SNIFF_DEAD = spi_slave_get_trans_result(SPI3_HOST, &r, pdMS_TO_TICKS(200)) != ESP_OK;
      if (SNIFF_DEAD)
        ESP_LOGE(TAG, "sniffer stuck, wire capture stopped");
    }
    c.cur.wire_bits = bits;
    const auto &sent = c.cur.mosi;
    if (bits < 0) {
      WIRE_FAIL++;
    } else if (sent.size() > SNIFF) {
      WIRE_LONG++;
    } else {
      c.cur.wire.assign(s_rx, s_rx + std::min<size_t>(SNIFF, (bits + 7) / 8));
      bool same = (size_t) bits == sent.size() * 8;
      for (size_t i = 0; same && i < sent.size(); i++)
        same = ((this->unknown_ >> i) & 1) || s_rx[i] == sent[i];  // read_array MOSI bytes are not known
      if (same) {
        WIRE_OK++;
      } else {
        WIRE_BAD++;
      }
    }
#endif
    c.end();
  }
  uint8_t transfer(uint8_t data) override {
    Chip &c = CHIPS[this->idx_];
    c.cur.kinds += 't';
    const uint8_t real = this->hw_->transfer(data);
    const uint8_t reply = c.passthru ? real : c.reply();
    c.byte(data, reply);
    return reply;
  }
  void transfer(uint8_t *ptr, size_t length) override {
    Chip &c = CHIPS[this->idx_];
    c.cur.kinds += 'p' + std::to_string(length);
    std::vector<uint8_t> tx(ptr, ptr + length);
    this->hw_->transfer(ptr, length);
    for (size_t i = 0; i < length; i++) {
      if (!c.passthru)
        ptr[i] = c.reply();
      c.byte(tx[i], ptr[i]);
    }
  }
  void transfer(const uint8_t *txbuf, uint8_t *rxbuf, size_t length) override {
    Chip &c = CHIPS[this->idx_];
    c.cur.kinds += 'x' + std::to_string(length);
    // txbuf and rxbuf may be the same buffer
    const std::vector<uint8_t> tx =
        txbuf != nullptr ? std::vector<uint8_t>(txbuf, txbuf + length) : std::vector<uint8_t>(length);
    this->hw_->transfer(txbuf, rxbuf, length);
    for (size_t i = 0; i < length; i++) {
      const uint8_t r = (c.passthru && rxbuf != nullptr) ? rxbuf[i] : c.reply();
      if (rxbuf != nullptr)
        rxbuf[i] = r;
      c.byte(tx[i], r);
    }
  }
  void write_array(const uint8_t *ptr, size_t length) override {
    Chip &c = CHIPS[this->idx_];
    c.cur.kinds += 'w' + std::to_string(length);
    this->hw_->write_array(ptr, length);
    for (size_t i = 0; i < length; i++)
      c.byte(ptr[i], c.reply());
  }
  // the MOSI bytes are whatever the delegate's buffer holds: recorded as 00 and left out of the wire check
  void read_array(uint8_t *ptr, size_t length) override {
    Chip &c = CHIPS[this->idx_];
    c.cur.kinds += 'r' + std::to_string(length);
#ifdef SPIREC_SNIFF
    for (size_t i = c.cur.mosi.size(); i < c.cur.mosi.size() + length && i < 64; i++)
      this->unknown_ |= 1ULL << i;
#endif
    this->hw_->read_array(ptr, length);
    for (size_t i = 0; i < length; i++) {
      if (!c.passthru)
        ptr[i] = c.reply();
      c.byte(0, ptr[i]);
    }
  }
  // 16 bit writes go to the real delegate as they are; the bytes are recorded in the device's bit order
  void write(uint16_t data, size_t num_bits) override {
    CHIPS[this->idx_].cur.kinds += 'v' + std::to_string(num_bits);
    this->hw_->write(data, num_bits);
    this->record16_(data, (num_bits + 7) / 8);
  }
  void write16(uint16_t data) override {
    CHIPS[this->idx_].cur.kinds += 'h';
    this->hw_->write16(data);
    this->record16_(data, 2);
  }
  void write_array16(const uint16_t *data, size_t length) override {
    CHIPS[this->idx_].cur.kinds += 'a' + std::to_string(length);
    this->hw_->write_array16(data, length);
    for (size_t i = 0; i < length; i++)
      this->record16_(data[i], 2);
  }
  bool is_ready() override { return this->hw_->is_ready(); }

 protected:
  void record16_(uint16_t v, size_t n) {
    Chip &c = CHIPS[this->idx_];
    const uint8_t hi = v >> 8, lo = v & 0xFF;
    if (n == 1) {
      c.byte(lo, c.reply());
      return;
    }
    const bool lsb = this->mode_ & 4;
    c.byte(lsb ? lo : hi, c.reply());
    c.byte(lsb ? hi : lo, c.reply());
  }
  spi::SPIDelegate *hw_;
  int idx_, cs_pad_, mode_;
#ifdef SPIREC_SNIFF
  bool queued_{false};
  uint64_t unknown_{0};  // MOSI positions of this window that read_array sent
  spi_slave_transaction_t t_{};
#endif
};

// on_boot 999: after the bus set up, before the devices. A device's own spi_setup() then finds a delegate and keeps
// it ("Device already registered").
inline void attach_hw(spi::SPIComponent *bus, spi::SPIClient *dev, int idx, uint32_t rate,
                      spi::SPIBitOrder order = spi::BIT_ORDER_MSB_FIRST) {
  GPIOPin *cs = dev->*get(CsTag());
  const spi::SPIMode mode = dev->*get(ModeTag());
  const int pad = cs != nullptr && cs->is_internal() ? static_cast<InternalGPIOPin *>(cs)->get_pin() : -1;
#ifdef SPIREC_SNIFF
  if (pad < 0) {
    ESP_LOGE(TAG, "%s: the sniffer needs an internal CS pin, not attached", CHIPS[idx].name);
    return;
  }
#endif
  auto *owner = new spi::SPIClient(order, mode, rate);
  spi::SPIDelegate *hw =
      bus->register_device(owner, mode, order, rate, cs, dev->*get(ReleaseTag()), dev->*get(WriteOnlyTag()));
  dev->*get(DelegateTag()) = new Tee(hw, idx, pad, (int) mode | (order == spi::BIT_ORDER_LSB_FIRST ? 4 : 0));
  ESP_LOGI(TAG, "tee on %s (CS pad %d, mode %d)", CHIPS[idx].name, pad, (int) mode);
}
#endif

// Lines stay under the default 512 byte logger buffer: a full line is logged and continues as "REC +"
static char line[400];
inline size_t hex(size_t o, const uint8_t *v, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (o + 16 > sizeof(line)) {  // room for " /" and " xN" after the bytes
      ESP_LOGI(TAG, "%s", line);
      o = snprintf(line, sizeof(line), "REC +");
    }
    o += snprintf(line + o, sizeof(line) - o, " %02X", v[i]);
  }
  return o;
}
inline size_t hex(size_t o, const std::vector<uint8_t> &v) { return hex(o, v.data(), v.size()); }

inline void dump(const char *phase, bool last = false) {
  for (int i = 0; i < NCHIPS; i++) {
    Chip &c = CHIPS[i];
    ESP_LOGI(TAG, "REC CASE %s %s", c.name, phase);
    for (size_t k = 0; k < c.log.size();) {
      size_t n = 1;
      uint32_t reps = c.log[k].n;
      while (k + n < c.log.size() && c.log[k + n] == c.log[k])
        reps += c.log[k + n++].n;
      const Window &w = c.log[k];
      size_t o = snprintf(line, sizeof(line), "REC T");
      o = hex(o, w.mosi);
      o += snprintf(line + o, sizeof(line) - o, " /");
      o = hex(o, w.miso);
      if (reps > 1)
        snprintf(line + o, sizeof(line) - o, " x%u", (unsigned) reps);
      ESP_LOGI(TAG, "%s", line);
#ifdef SPIREC_HW
      ESP_LOGI(TAG, "REC K %s", w.kinds.c_str());
#endif
#ifdef SPIREC_SNIFF
      o = snprintf(line, sizeof(line), "REC W bits=%d", w.wire_bits);
      hex(o, w.wire);
      ESP_LOGI(TAG, "%s", line);
#endif
      k += n;
      (esphome::delay)(3);
      App.feed_wdt();
    }
    hex(snprintf(line, sizeof(line), "REC REGS"), c.regs, sizeof(c.regs));
    ESP_LOGI(TAG, "%s", line);
    ESP_LOGI(TAG, "REC END windows=%u bytes=%u dropped=%u", (unsigned) c.windows, (unsigned) c.bytes,
             (unsigned) c.dropped);
    c.log.clear();
    (esphome::delay)(15);
    App.feed_wdt();
  }
#ifdef USE_SENSOR
  for (auto *s : App.get_sensors()) {
    uint32_t bits;
    float v = s->state;
    memcpy(&bits, &v, 4);
    ESP_LOGI(TAG, "REC S %s %08" PRIX32 " %.6g", LOG_STR_ARG(s->get_log_name()), bits, v);
  }
#endif
#ifdef SPIREC_SNIFF
  ESP_LOGI(TAG, "WIRE ok=%u differ=%u over%u=%u no_capture=%u", (unsigned) WIRE_OK, (unsigned) WIRE_BAD,
           (unsigned) SNIFF, (unsigned) WIRE_LONG, (unsigned) WIRE_FAIL);
#endif
  ESP_LOGI(TAG, "REC PHASE DONE %s", phase);
  if (last)
    STOPPED = true;
}

// ---------------------------------------------------------------- per chip registers
inline void le16(Chip &c, int reg, uint16_t v) {
  c.regs[reg & 0xFF] = v & 0xFF;
  c.regs[(reg + 1) & 0xFF] = v >> 8;
}
inline void bosch_raw(Chip &c) {
  // 0xF7..0xFE: pressure 415148, temperature 519888, humidity 0x6A3C
  const uint32_t p = 415148, t = 519888;
  const uint8_t raw[8] = {(uint8_t) (p >> 12),
                          (uint8_t) (p >> 4),
                          (uint8_t) (p << 4),
                          (uint8_t) (t >> 12),
                          (uint8_t) (t >> 4),
                          (uint8_t) (t << 4),
                          0x6A,
                          0x3C};
  memcpy(&c.regs[0x77], raw, 8);
}
inline void bosch_calib(Chip &c) {
  const uint16_t cal[12] = {27504, 26435, (uint16_t) -1000, 36477, (uint16_t) -10685, 3024,
                            2855,  140,   (uint16_t) -7,    15500, (uint16_t) -14600, 6000};
  for (int i = 0; i < 12; i++)
    le16(c, 0x08 + 2 * i, cal[i]);
}
// BME280/BMP280 status 0xF3: never busy
static uint8_t bosch_hook(Chip &, int a, uint8_t v) { return a == 0x73 ? 0 : v; }
inline void setup_bme280(Chip &c) {
  c.regs[0x50] = 0x60;  // 0xD0 chip id
  bosch_calib(c);
  c.regs[0x21] = 75;   // 0xA1 H1
  le16(c, 0x61, 355);  // 0xE1 H2
  c.regs[0x63] = 0;
  c.regs[0x64] = 0x14;
  c.regs[0x65] = 0x0D;
  c.regs[0x66] = 0x00;
  c.regs[0x67] = 30;
  bosch_raw(c);
}
inline void setup_bmp280(Chip &c) {
  c.regs[0x50] = 0x58;
  bosch_calib(c);
  bosch_raw(c);
}
// BMP3xx: error clear, command ready and data ready, power-on event, data-ready interrupt
static uint8_t bmp3_hook(Chip &, int a, uint8_t v) {
  switch (a) {
    case 0x02:
      return 0;
    case 0x03:
      return 0x70;
    case 0x10:
      return 0x01;
    case 0x11:
      return 0x08;
    default:
      return v;
  }
}
inline void setup_bmp3xx(Chip &c) { c.regs[0x00] = 0x50; }
// BMP581: interrupt status data ready + power-on reset, status core and NVM ready, no errors
static uint8_t bmp581_hook(Chip &, int a, uint8_t v) {
  if (a == 0x27)
    return 0x11;
  if (a == 0x28)
    return 0x83;
  return v;
}
inline void setup_bmp581(Chip &c) { c.regs[0x01] = 0x50; }
// ENS160: data status normal with new data
static uint8_t ens160_hook(Chip &, int a, uint8_t v) { return a == 0x20 ? 0x02 : v; }
inline void setup_ens160(Chip &c) {
  c.regs[0x00] = 0x60;
  c.regs[0x01] = 0x01;
}
// SPA06: MEAS_CFG reports coefficients, sensor, temperature and pressure ready
static uint8_t spa06_hook(Chip &, int a, uint8_t v) { return a == 0x08 ? (v | 0xF0) : v; }
inline void setup_spa06(Chip &c) { c.regs[0x0D] = 0x11; }
// ICM-20689: soft reset bit self-clears
static uint8_t icm_hook(Chip &, int a, uint8_t v) { return a == 0x6B ? (v & 0x7F) : v; }
inline void setup_icm20689(Chip &c) { c.regs[0x75] = 0x98; }
// LIS2DW12: soft reset and boot bits self-clear; no event latched
static uint8_t lis_hook(Chip &, int a, uint8_t v) {
  if (a == 0x21)
    return v & ~0xC0;
  if (a == 0x3A || a == 0x3B)
    return 0;
  return v;
}
inline void setup_lis2dw12(Chip &c) { c.regs[0x0F] = 0x44; }
// INA229 (4 bytes per register in the model): manufacturer "TI", device 0x2291
inline void setup_ina229(Chip &c) {
  c.regs[0x3E * 4] = 0x54;
  c.regs[0x3E * 4 + 1] = 0x49;
  c.regs[0x3F * 4] = 0x22;
  c.regs[0x3F * 4 + 1] = 0x91;
}
// MAX31856: no faults
static uint8_t max56_hook(Chip &, int a, uint8_t v) { return a == 0x0F ? 0 : v; }
inline void setup_max31856(Chip &c) {
  c.regs[0x0C] = 0x01;
  c.regs[0x0D] = 0x90;
  c.regs[0x0E] = 0x00;
}
// MAX31865: one-shot and fault detection bits self-clear, no faults, RTD fault bit clear
static uint8_t max65_hook(Chip &, int a, uint8_t v) {
  if (a == 0x00)
    return v & ~0x2E;
  if (a == 0x07)
    return 0;
  if (a == 0x02)
    return v & ~0x01;
  return v;
}
inline void setup_max31865(Chip &c) {
  c.regs[0x01] = 0x40;
  c.regs[0x02] = 0x00;
}
// MCP2515: CANSTAT follows the requested operation mode
static uint8_t mcp2515_hook(Chip &c, int a, uint8_t v) {
  if (a == 0x0E)
    return (c.regs[0x0F] & 0xE0) | (v & 0x1F);
  if (a == 0x2C)  // CANINTF
    return c.rx_pending ? (v | 0x01) : (v & ~0x01);
  if (a == 0x30 || a == 0x40 || a == 0x50)  // TXBnCTRL: never pending
    return v & ~0x08;
  return v;
}
inline void setup_mcp2515(Chip &c) {
  memset(c.regs, 0, 128);
  c.regs[0x0F] = 0x87;
  c.regs[0x0E] = 0x80;
}
// queue a standard frame 0x123 with 8 bytes in RXB0
inline void mcp2515_rx(Chip &c) {
  const uint8_t f[13] = {0x24, 0x60, 0, 0, 8, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
  memcpy(&c.regs[0x61], f, sizeof(f));
  c.rx_pending = true;
}
inline void setup_mcp23s(Chip &c) {
  memset(c.regs, 0, 0x20);
  c.regs[0x00] = 0xFF;  // IODIR
  c.regs[0x01] = 0xFF;
  c.regs[0x09] = 0xA5;  // GPIO (08) / GPIOA... pattern
  c.regs[0x12] = 0x5A;
  c.regs[0x13] = 0xC3;
}
// RC522: version 0x92, no FIFO data, command register idle
static uint8_t rc522_hook(Chip &, int a, uint8_t v) {
  if (a == 0x37)
    return 0x92;
  if (a == 0x01)
    return 0;  // CommandReg: Idle, soft reset done
  if (a == 0x0A)
    return 0;  // FIFOLevel
  return v;
}
inline void setup_rc522(Chip &) {}
// CC1101: PARTNUM 0x00, VERSION 0x14, MARCSTATE follows the last strobe, FIFOs empty
static uint8_t cc1101_hook(Chip &, int a, uint8_t v) {
  switch (a) {
    case 0xB0:
      return 0x00;
    case 0xB1:
      return 0x14;
    case 0xB5: {  // SRX: RX, SFSTXON: FSTXON, STX: TX once then IDLE (packet sent)
      const uint8_t s = CC_STROBE;
      if (s == 0x35)
        CC_STROBE = 0x36;
      return s == 0x34 ? 0x0D : s == 0x35 ? 0x13 : s == 0x31 ? 0x12 : 0x01;
    }
    case 0xBA:
    case 0xBB:
      return 0;
    default:
      return v;
  }
}
inline void setup_cc1101(Chip &) {}
// SX127x: version 0x12, image calibration done at once, FIFO (0x00) fixed and fed from rxq
static uint8_t sx127x_hook(Chip &, int a, uint8_t v) {
  if (a == 0x42)
    return 0x12;
  if (a == 0x3B)
    return v & ~0x20;
  return v;
}
inline void setup_sx127x(Chip &c) {
  memset(c.regs, 0, 128);
  c.regs[0x01] = 0x01;
  c.fixed = 0;
}
// queue a LoRa packet of len bytes (pattern seeded by b0) for the next DIO0 poll
inline void sx127x_rx(Chip &c, size_t len, uint8_t b0) {
  c.rxq.clear();
  c.rxi = 0;
  for (size_t i = 0; i < len; i++)
    c.rxq.push_back((uint8_t) (b0 + i * 7));
  c.regs[0x12] = 0x40;
  c.regs[0x13] = (uint8_t) len;
  c.regs[0x10] = 0x20;
  c.regs[0x1A] = 0x55;
  c.regs[0x19] = 0xF6;
  c.rx_pending = true;
}
// DIO0: high while the model is in TX, or while a received packet waits in the FIFO (reading it does not clear it)
class DioPin : public NopPin {
 public:
  explicit DioPin(int idx) : idx_(idx) {}
  bool digital_read() override {
    Chip &c = CHIPS[this->idx_];
    if ((c.regs[0x01] & 7) == 3)
      return true;
    if (c.rx_pending && c.rxi >= c.rxq.size())
      c.rx_pending = false;  // the FIFO was read out
    return c.rx_pending;
  }

 protected:
  int idx_;
};
// ST25R3916: IC identity 0x2A, IRQ registers report the oscillator stable
static uint8_t st25r_hook(Chip &, int a, uint8_t v) {
  if (a == 0x3F)
    return 0x2A;
  if (a == 0x1A)  // IRQ main: osc
    return 0x80;
  return v;
}
inline void setup_st25r(Chip &) {}
inline void setup_ade7953(Chip &) {}
inline void setup_as3935(Chip &) {}
}  // namespace spirec
