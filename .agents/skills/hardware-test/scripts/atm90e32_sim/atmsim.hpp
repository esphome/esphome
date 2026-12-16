#pragma once
// Fake ATM90E32 behind a software SPI bus (ESP32 with ESP-IDF, or ESP8266). The bus's CLK/MOSI/MISO pins and each hub's
// CS pin are swapped for fake GPIOPin objects at on_boot priority 1001, before the bus sets up at 1000, so no real pad
// is ever driven, and the real SPIDelegateBitBash clocks every bit into this model. Works with any atm90e32
// revision: only public setters.
//
// Frame (mode 3, MSB first): 16-bit address word (bit 15 = read, bits 9..0 = register) then 16 data bits. A read
// returns R[addr]; a write stores it. LastSPIData (0x78) follows the data of every other read and every write.
// Every transaction is counted per register (reads and writes apart) and in total; counts are per CS pin owner.
#include "esphome/components/spi/spi.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace atmsim {
using namespace esphome;
static const char *const TAG = "atmsim";
static constexpr uint16_t LASTSPIDATA = 0x78;

struct Model {
  uint16_t R[1024]{};
  uint16_t rd[1024]{};  // reads per register since reset_counts()
  uint16_t wr[1024]{};  // writes per register since reset_counts()
  uint32_t txn{0}, bad_len{0};
  // framing
  bool sel{false}, mosi{false};
  uint8_t bits{0};
  uint32_t in{0};
  uint16_t addr{0}, out{0};
  bool is_read{false};
} M;

inline void reset_counts() {
  memset(M.rd, 0, sizeof(M.rd));
  memset(M.wr, 0, sizeof(M.wr));
  M.txn = 0;
  M.bad_len = 0;
}

class NopPin : public GPIOPin {
 public:
  void setup() override {}
  void pin_mode(gpio::Flags) override {}
  gpio::Flags get_flags() const override { return gpio::FLAG_NONE; }
  bool digital_read() override { return false; }
  void digital_write(bool) override {}
  size_t dump_summary(char *buffer, size_t len) const override { return snprintf(buffer, len, "fake"); }
};
class MosiPin : public NopPin {
 public:
  void digital_write(bool v) override { M.mosi = v; }
};
class CsPin : public NopPin {
 public:
  explicit CsPin(const char *n) : name_(n) {}
  void digital_write(bool high) override {
    if (!high) {
      M.sel = true;
      M.bits = 0;
      M.in = 0;
    } else if (M.sel) {
      M.sel = false;
      if (M.bits != 32 && M.bits != 0)
        M.bad_len++;
    }
  }
  size_t dump_summary(char *buffer, size_t len) const override { return snprintf(buffer, len, "%s", this->name_); }

 protected:
  const char *name_;
};
// The delegate writes MOSI, then reads MISO once per bit; the read drives the bit engine.
class MisoPin : public NopPin {
 public:
  bool digital_read() override {
    if (!M.sel)
      return false;
    bool b = false;
    if (M.bits >= 16 && M.bits < 32 && M.is_read)
      b = (M.out >> (31 - M.bits)) & 1;
    M.in = (M.in << 1) | (M.mosi ? 1 : 0);
    if (M.bits < 33)
      M.bits++;  // stops at 33 so a long frame still counts as bad_len
    if (M.bits == 16) {
      M.is_read = (M.in & 0x8000) != 0;
      M.addr = M.in & 0x3FF;
      if (M.is_read) {
        M.out = M.R[M.addr];
        M.rd[M.addr]++;
        M.txn++;
        if (M.addr != LASTSPIDATA)
          M.R[LASTSPIDATA] = M.out;
      }
    } else if (M.bits == 32 && !M.is_read) {
      const uint16_t v = M.in & 0xFFFF;
      M.wr[M.addr]++;
      M.txn++;
      if (M.addr != LASTSPIDATA)
        M.R[M.addr] = v;
      M.R[LASTSPIDATA] = v;
    }
    return b;
  }
};

static NopPin CLK;
static MosiPin MOSI;
static MisoPin MISO;

// on_boot priority 1001: before the SPI bus setup, so the real pads are never set up
inline void install(spi::SPIComponent *bus) {
  bus->set_clk(&CLK);
  bus->set_mosi(&MOSI);
  bus->set_miso(&MISO);
  ESP_LOGI(TAG, "fake ATM90E32 installed");
}

// Compact "addr:reads/writes" list of every register touched since reset_counts(), sorted by address
inline void log_counts(const char *label) {
  char buf[512];
  size_t n = 0;
  uint32_t reads = 0, writes = 0;
  for (uint16_t a = 0; a < 1024; a++) {
    reads += M.rd[a];
    writes += M.wr[a];
    if ((M.rd[a] || M.wr[a]) && n < sizeof(buf) - 24)
      n += snprintf(buf + n, sizeof(buf) - n, " %03X:%u/%u", a, M.rd[a], M.wr[a]);
  }
  buf[n] = 0;
  ESP_LOGI(TAG, "COUNT %s txn=%u reads=%u writes=%u emm0=%u emm1=%u bad=%u |%s", label, (unsigned) M.txn,
           (unsigned) reads, (unsigned) writes, M.rd[0x71], M.rd[0x72], (unsigned) M.bad_len, buf);
}
}  // namespace atmsim
