#pragma once
// Simulated serial NOR flash chip (GD25Q64 / W25Q64 style) behind an ESPHome software SPI bus (ESP32, ESP-IDF).
// Written from the datasheets, not from any driver's test fake.
//
// Hook: at on_boot priority 1001 (before the SPI bus at 1000 and the chip driver), install() swaps fake GPIOPin
// objects into the bus (CLK/MOSI/MISO) and into the driver (CS, and WP/HOLD if given), so the real
// SPIDelegateBitBash clocks every bit into this model. MISO is read once per bit and drives the bit engine.
//
// Modelled commands: 9F JEDEC ID, 03 read, 0B fast read (one dummy byte), 06 WREN, 04 WRDI, 05 RDSR,
// 02 page program, 20 sector erase (4 KiB), B9 deep power-down, AB release from deep power-down.
// Rules: program/erase need WEL and clear it; program only clears bits (AND); page program wraps inside its
// 256 byte page; program/erase/WREN/B9 execute on CS rise and only at a byte boundary (sector erase only with
// exactly 4 bytes); while WIP is set every command except 05 is ignored and counted (busy_viol); in deep
// power-down every command except AB is ignored and counted (dpd_ign), MISO floats (0xFF); a command sooner
// than T_RES1 after AB is ignored and counted (too_early). WIP timing by esp_timer_get_time(): page program
// 0.7 ms, sector erase 45 ms (typical), scaled by time_scale_pct; stuck_next makes the next program/erase never
// finish. Block protect bits in status_bits refuse program/erase (counted as prot_refused).
// Storage: MEM in PSRAM (EXT_RAM_NOINIT_ATTR) so it survives a software restart; Persist in RTC_NOINIT memory
// keeps deep power-down state and a ring of the last commands across a restart.
#include <cstring>
#include <esp_attr.h>
#include <esp_rom_crc.h>
#include <esp_timer.h>
#include <esp_system.h>
#include "esp32s3/rom/cache.h"
#include "esphome/components/spi/spi.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#ifndef NORSIM_MEM_SIZE
#define NORSIM_MEM_SIZE (8u * 1024u * 1024u)
#endif

namespace norsim {
using namespace esphome;
static const char *const TAG = "norsim";

static constexpr uint32_t MEM_SIZE = NORSIM_MEM_SIZE;
static constexpr int64_t T_RES1_US = 20;  // GD25Q64: tRES1 20 us max (W25Q64: 3 us)

// The first bytes of PSRAM are rewritten at boot (MSPI timing calibration pattern on octal PSRAM), so the array
// starts after a 64 KiB guard.
static constexpr uint32_t GUARD = 64 * 1024;
EXT_RAM_NOINIT_ATTR uint8_t MEM_RAW[GUARD + MEM_SIZE];
static uint8_t *const MEM = MEM_RAW + GUARD;

struct Ring {
  uint8_t cmd;
  uint8_t flags;  // 1 ignored busy, 2 ignored dpd, 4 too early
  uint16_t n;     // bytes in frame
  uint32_t addr;
};

struct Persist {
  uint32_t magic;
  bool dpd;
  uint32_t ring_pos;
  Ring ring[32];
  // counters carried over a restart, for the shutdown check
  uint32_t dpd_ign_total;
  uint32_t b9_total;  // every B9 frame start, also while busy or in deep power-down
};
RTC_NOINIT_ATTR Persist P;
static constexpr uint32_t MAGIC = 0x4E4F5231;

struct Model {
  uint8_t jedec[3]{0xC8, 0x40, 0x17};
  bool absent{false};  // no chip: MISO is fill
  uint8_t fill{0xFF};
  uint8_t status_bits{0};  // BP bits etc. (bits 2..7)
  bool wel{false};
  int64_t busy_until{0};
  bool stuck{false};
  bool stuck_next{false};
  uint32_t time_scale_pct{100};
  uint32_t page_us{700}, erase_us{45000};
  uint32_t override_page_us{0}, override_erase_us{0};
  int64_t release_at{-1000000};
  // write window check: program/erase outside both windows counts oob
  uint32_t win_lo[2]{0, 0}, win_hi[2]{0xFFFFFFFF, 0};
  // counters
  uint32_t cmds{0}, busy_viol{0}, busy_viol_ab{0}, dpd_ign{0}, too_early{0}, wel_missing{0}, page_wrap{0}, partial{0},
      bad_len{0}, unknown{0}, oob{0}, prot_refused{0}, programs{0}, erases{0}, prog_bytes{0}, reads{0}, read_bytes{0},
      rdsr{0}, jedec_reads{0}, ab{0}, b9{0}, wren{0}, wrdi{0}, set_ones{0};
  uint32_t first_cmds[8]{};
  uint32_t nfirst{0};
  uint8_t last_busy_viol_cmd{0};
  // frame state
  bool sel{false}, mosi{false}, ignored{false};
  uint8_t ign_flags{0};
  uint8_t bit{0}, in{0}, out{0}, cmd{0};
  uint32_t pos{0}, addr{0}, rd_addr{0};
  uint8_t page[256];
  bool touched[256];
  uint32_t prog_n{0};
} M;

inline uint32_t chip_size() {
  uint8_t c = M.jedec[2];
  if (c < 10 || c > 31)
    return MEM_SIZE;
  uint32_t s = 1u << c;
  return s > MEM_SIZE ? MEM_SIZE : s;
}
inline uint32_t mask(uint32_t a) { return a & (chip_size() - 1); }
inline bool busy() { return M.stuck || esp_timer_get_time() < M.busy_until; }
inline uint8_t status() { return (busy() ? 0x03 : (M.wel ? 0x02 : 0)) | (M.status_bits & 0xFC); }

inline void ring_add(uint8_t cmd, uint8_t flags, uint32_t n, uint32_t addr) {
  Ring &r = P.ring[P.ring_pos % 32];
  r.cmd = cmd;
  r.flags = flags;
  r.n = n > 0xFFFF ? 0xFFFF : n;
  r.addr = addr;
  P.ring_pos++;
}

inline void check_window(uint32_t a, uint32_t len) {
  for (int i = 0; i < 2; i++)
    if (a >= M.win_lo[i] && a + len <= M.win_hi[i])
      return;
  M.oob++;
  ESP_LOGW(TAG, "OOB write/erase at 0x%06X len %u", (unsigned) a, (unsigned) len);
}

inline void start_busy(uint32_t us) {
  if (M.stuck_next) {
    M.stuck_next = false;
    M.stuck = true;
    return;
  }
  M.busy_until = esp_timer_get_time() + (int64_t) us * M.time_scale_pct / 100;
}

// Output byte for frame position pos (pos 0 is the command byte itself)
inline uint8_t out_byte() {
  if (M.absent)
    return M.fill;
  if (M.pos == 0 || M.ignored)
    return 0xFF;
  switch (M.cmd) {
    case 0x05:
      return status();
    case 0x9F:
      return M.pos <= 3 ? M.jedec[M.pos - 1] : 0xFF;
    case 0x03:
      if (M.pos >= 4) {
        M.read_bytes++;
        return MEM[mask(M.rd_addr++)];
      }
      return 0xFF;
    case 0x0B:
      if (M.pos >= 5) {
        M.read_bytes++;
        return MEM[mask(M.rd_addr++)];
      }
      return 0xFF;
    case 0xAB:
      return M.pos >= 4 ? (uint8_t) (M.jedec[2] - 1) : 0xFF;
    default:
      return 0xFF;
  }
}

inline void in_byte(uint8_t v) {
  if (M.absent)
    return;
  if (M.pos == 0) {
    M.cmd = v;
    M.cmds++;
    if (M.nfirst < 8)
      M.first_cmds[M.nfirst++] = v;
    M.ignored = false;
    M.ign_flags = 0;
    if (v == 0xB9)
      P.b9_total++;
    const int64_t now = esp_timer_get_time();
    if (P.dpd && v != 0xAB) {
      M.ignored = true;
      M.ign_flags |= 2;
      M.dpd_ign++;
      P.dpd_ign_total++;
    } else if (busy() && v != 0x05) {
      M.ignored = true;
      M.ign_flags |= 1;
      if (v == 0xAB) {
        M.busy_viol_ab++;
      } else {
        M.busy_viol++;
        M.last_busy_viol_cmd = v;
        ESP_LOGW(TAG, "BUSYVIOL cmd 0x%02X while busy", v);
      }
    } else if (v != 0xAB && now - M.release_at < T_RES1_US) {
      M.ignored = true;
      M.ign_flags |= 4;
      M.too_early++;
    }
    M.addr = 0;
    M.prog_n = 0;
    if (v == 0x02) {
      memset(M.page, 0xFF, sizeof(M.page));
      memset(M.touched, 0, sizeof(M.touched));
    }
    return;
  }
  if (M.ignored)
    return;
  if (M.pos <= 3 && (M.cmd == 0x03 || M.cmd == 0x0B || M.cmd == 0x02 || M.cmd == 0x20)) {
    M.addr = (M.addr << 8) | v;
    if (M.pos == 3)
      M.rd_addr = M.addr;
    return;
  }
  if (M.cmd == 0x02) {
    const uint32_t idx = ((M.addr & 0xFF) + M.prog_n) & 0xFF;
    if ((M.addr & 0xFF) + M.prog_n == 256)
      M.page_wrap++;
    M.page[idx] = v;
    M.touched[idx] = true;
    M.prog_n++;
  }
}

// CS rising edge: execute the frame
inline void frame_end(bool byte_aligned) {
  const uint8_t cmd = M.cmd;
  const uint32_t n = M.pos;
  if (n == 0) {
    M.partial += !byte_aligned;  // a truncated opcode
    return;
  }
  uint8_t flags = M.ign_flags;
  if (M.absent) {
    return;
  }
  if (!byte_aligned) {
    M.partial++;
    flags |= 8;
  }
  ring_add(cmd, flags, n, M.addr);
  if (M.ignored || !byte_aligned)
    return;
  switch (cmd) {
    case 0x05:
      M.rdsr++;
      break;
    case 0x9F:
      M.jedec_reads++;
      break;
    case 0x03:
    case 0x0B:
      M.reads++;
      break;
    case 0x06:
    case 0x04:
    case 0xB9:
      // a real chip ignores these when more than the opcode byte was clocked
      if (n != 1) {
        M.bad_len++;
        break;
      }
      if (cmd == 0x06) {
        M.wren++;
        M.wel = true;
      } else if (cmd == 0x04) {
        M.wrdi++;
        M.wel = false;
      } else {
        M.b9++;
        P.dpd = true;
      }
      break;
    case 0xAB:
      M.ab++;
      P.dpd = false;
      M.release_at = esp_timer_get_time();
      break;
    case 0x02: {
      if (n < 5) {
        M.bad_len++;
        break;
      }
      if (!M.wel) {
        M.wel_missing++;
        ESP_LOGW(TAG, "program without WEL at 0x%06X", (unsigned) M.addr);
        break;
      }
      M.wel = false;
      if (M.status_bits & 0x1C) {
        M.prot_refused++;
        break;
      }
      const uint32_t base = mask(M.addr) & ~0xFFu;
      check_window(base + (M.addr & 0xFF), M.prog_n > 256 ? 256 : M.prog_n);
      for (uint32_t i = 0; i < 256; i++) {
        if (!M.touched[i])
          continue;
        uint8_t &m = MEM[base + i];
        if ((uint8_t) (~m & M.page[i]) != 0)
          M.set_ones++;
        m &= M.page[i];
      }
      M.programs++;
      M.prog_bytes += M.prog_n;
      start_busy(M.override_page_us ? M.override_page_us : M.page_us);
      break;
    }
    case 0x20: {
      if (n != 4) {
        M.bad_len++;
        break;
      }
      if (!M.wel) {
        M.wel_missing++;
        ESP_LOGW(TAG, "erase without WEL at 0x%06X", (unsigned) M.addr);
        break;
      }
      M.wel = false;
      if (M.status_bits & 0x1C) {
        M.prot_refused++;
        break;
      }
      const uint32_t a = mask(M.addr) & ~0xFFFu;
      check_window(a, 4096);
      memset(&MEM[a], 0xFF, 4096);
      M.erases++;
      start_busy(M.override_erase_us ? M.override_erase_us : M.erase_us);
      break;
    }
    default:
      M.unknown++;
      ESP_LOGW(TAG, "unknown command 0x%02X", cmd);
      break;
  }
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
class LevelPin : public NopPin {
 public:
  void setup() override { this->setups++; }
  void digital_write(bool v) override {
    this->level = v;
    this->writes++;
  }
  bool level{false};
  uint32_t writes{0}, setups{0};
};
class MosiPin : public NopPin {
 public:
  void digital_write(bool v) override { M.mosi = v; }
};
class CsPin : public NopPin {
 public:
  void digital_write(bool high) override {
    if (!high) {
      if (!M.sel) {
        M.sel = true;
        M.pos = M.bit = M.in = 0;
      }
    } else if (M.sel) {
      M.sel = false;
      frame_end(M.bit == 0);
    }
  }
};
class MisoPin : public NopPin {
 public:
  bool digital_read() override {
    if (!M.sel)
      return true;
    if (M.bit == 0)
      M.out = out_byte();
    const bool b = (M.out >> (7 - M.bit)) & 1;
    M.in = (M.in << 1) | (M.mosi ? 1 : 0);
    if (++M.bit == 8) {
      in_byte(M.in);
      M.bit = 0;
      M.in = 0;
      M.pos++;
    }
    return b;
  }
};

static NopPin CLK;
static MosiPin MOSI;
static MisoPin MISO;
static CsPin CS;
static LevelPin WP, HOLD;

inline uint32_t crc_range(uint32_t lo, uint32_t hi) { return esp_rom_crc32_le(0, &MEM[lo], hi - lo); }

inline void log_counters(const char *label) {
  ESP_LOGI(TAG,
           "COUNT %s cmds=%u busy_viol=%u busy_viol_ab=%u dpd_ign=%u too_early=%u wel_missing=%u page_wrap=%u "
           "partial=%u bad_len=%u unknown=%u oob=%u prot_refused=%u set_ones=%u",
           label, (unsigned) M.cmds, (unsigned) M.busy_viol, (unsigned) M.busy_viol_ab, (unsigned) M.dpd_ign,
           (unsigned) M.too_early, (unsigned) M.wel_missing, (unsigned) M.page_wrap, (unsigned) M.partial,
           (unsigned) M.bad_len, (unsigned) M.unknown, (unsigned) M.oob, (unsigned) M.prot_refused,
           (unsigned) M.set_ones);
  ESP_LOGI(TAG,
           "OPS %s programs=%u prog_bytes=%u erases=%u reads=%u read_bytes=%u rdsr=%u jedec=%u ab=%u b9=%u wren=%u "
           "wrdi=%u",
           label, (unsigned) M.programs, (unsigned) M.prog_bytes, (unsigned) M.erases, (unsigned) M.reads,
           (unsigned) M.read_bytes, (unsigned) M.rdsr, (unsigned) M.jedec_reads, (unsigned) M.ab, (unsigned) M.b9,
           (unsigned) M.wren, (unsigned) M.wrdi);
}

// Formats the last_n commands before ring position pos as " CMD/bytes[B|D|E]" (busy, deep power-down, too early)
inline void ring_str(char *buf, size_t size, const Ring *ring, uint32_t pos, uint32_t last_n) {
  const uint32_t n = pos < last_n ? pos : last_n;
  size_t k = 0;
  buf[0] = 0;
  for (uint32_t i = pos - n; i != pos && k < size; i++) {
    const Ring &r = ring[i % 32];
    k += snprintf(buf + k, size - k, " %02X/%u%s", r.cmd, (unsigned) r.n,
                  r.flags & 1 ? "B" : (r.flags & 2 ? "D" : (r.flags & 4 ? "E" : "")));
  }
}

inline void log_ring(const char *label, uint32_t last_n) {
  char buf[400];
  ring_str(buf, sizeof(buf), P.ring, P.ring_pos, last_n);
  ESP_LOGI(TAG, "RING %s%s", label, buf);
}

// fresh: power-on state (array erased, not in deep power-down). Returns the shutdown handler registration result.
template<typename D> inline esp_err_t install(spi::SPIComponent *bus, D *dev, bool fresh) {
  if (fresh || P.magic != MAGIC) {
    memset(MEM, 0xFF, MEM_SIZE);
    memset(&P, 0, sizeof(P));
    P.magic = MAGIC;
  }
  // dirty PSRAM cache lines would be lost at a software restart
  const esp_err_t err = esp_register_shutdown_handler([]() { Cache_WriteBack_All(); });
  bus->set_clk(&CLK);
  bus->set_mosi(&MOSI);
  bus->set_miso(&MISO);
  dev->set_cs_pin(&CS);
  return err;
}

}  // namespace norsim
