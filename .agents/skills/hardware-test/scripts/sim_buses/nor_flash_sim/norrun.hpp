#pragma once
// Scenario runner for the simulated NOR chip (norsim.hpp). One firmware, one boot case per software restart:
// the case number lives in RTC_NOINIT memory; a flash or power-on reset starts at case 0 with an erased chip.
// Lines: "RES <name> OK|FAIL ..." checks, "OP P|C|E <chip addr> ..." raw writes for the host-side replay,
// "MEMCRC"/"DRVCRC" region CRCs, "COUNT"/"OPS" model counters, "CASE <n> ..." and "ALLDONE".
#include <esp_random.h>
#include <esp_system.h>
#include "esphome/components/filesystem/filesystem.h"
#include "esphome/components/nor_flash/nor_flash.h"
#include "esphome/core/application.h"
#include "norsim.hpp"

#ifndef NORRUN_SOAK_MS
#define NORRUN_SOAK_MS (15u * 60u * 1000u)
#endif

namespace norrun {
using namespace esphome;
using storage::BlockDevice;
using storage::StorageError;
using filesystem::FsError;
static const char *const TAG = "norrun";

static constexpr uint32_t BS = 4096;
// Partition layout from the YAML: p_raw 0..64K, p_fs 64K..1M+64K, p_rest to the end
static constexpr uint32_t RAW_FIRST = 0, FS_FIRST = 16, REST_FIRST = 272;
static constexpr uint32_t FS_LO = FS_FIRST * BS, FS_HI = REST_FIRST * BS;
static constexpr uint32_t LAST_CASE = 11;
static constexpr int NFILES = 8;

struct Run {
  uint32_t magic;
  uint32_t next_case;
  uint32_t crashes;
  uint32_t fails;
  uint32_t gen[NFILES];
  uint32_t len[NFILES];
  uint32_t r1crc, r2crc;
  uint32_t dpd_ign_end;
  uint32_t ring_end;
  uint32_t b9_end;
};
RTC_NOINIT_ATTR Run R;
static constexpr uint32_t RMAGIC = 0x52554E31;

nor_flash::NorFlash *NOR;
nor_flash::NorFlashPartition *PRAW, *PFS, *PREST;
filesystem::Filesystem *FS;
uint32_t CASE = 0;
uint32_t STEP = 0;
uint32_t T0 = 0;
uint32_t fails_this_boot = 0;
uint32_t REBOOT_AT = 0;
uint32_t OOB_EXPECTED = 0;
bool prev_dpd = false;
bool crashed = false;
uint32_t prev_dpd_ign = 0;
uint32_t prev_b9 = 0;
esp_err_t shutdown_handler_err = ESP_OK;
int unexpected_reset = -1;  // reset reason of a fresh start that was not a power-on, flash or USB reset
uint32_t prev_ring_pos = 0;
norsim::Ring prev_ring[32];
uint32_t rng = 0x12345678;
alignas(4) static uint8_t BUF[8192 + 64];
alignas(4) static uint8_t BUF2[8192 + 64];

inline uint32_t xs() {
  rng ^= rng << 13;
  rng ^= rng >> 17;
  rng ^= rng << 5;
  return rng;
}
inline uint8_t pat(uint32_t a, uint32_t seed) {
  return (uint8_t) (((a ^ (a >> 8) ^ (a >> 16)) * 13u + seed * 101u + (a >> 3)) & 0xFF);
}
inline const char *err(StorageError e) { return LOG_STR_ARG(storage::storage_error_to_string(e)); }
inline const char *ferr(FsError e) { return LOG_STR_ARG(filesystem::fs_error_to_string(e)); }

inline void res(const char *name, bool ok, const char *fmt = "", ...) {
  char buf[200];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (!ok) {
    fails_this_boot++;
    R.fails++;
  }
  ESP_LOGI(TAG, "RES c%u %s %s %s", (unsigned) CASE, name, ok ? "OK" : "FAIL", buf);
}

inline uint32_t first_block(BlockDevice *d) {
  if (d == PRAW)
    return RAW_FIRST;
  if (d == PFS)
    return FS_FIRST;
  if (d == PREST)
    return REST_FIRST;
  return 0;
}

inline StorageError prog(BlockDevice *d, uint32_t b, uint32_t off, uint32_t len, uint32_t seed, int cval = -1) {
  const uint32_t ca = (first_block(d) + b) * BS + off;
  for (uint32_t i = 0; i < len; i++)
    BUF[i] = cval >= 0 ? (uint8_t) cval : pat(ca + i, seed);
  StorageError e = d->program(b, off, BUF, len);
  if (e == StorageError::STORAGE_ERROR_NONE) {
    if (cval >= 0)
      ESP_LOGI(TAG, "OP C %06X %u %u", (unsigned) ca, (unsigned) len, (unsigned) cval);
    else
      ESP_LOGI(TAG, "OP P %06X %u %u", (unsigned) ca, (unsigned) len, (unsigned) seed);
  }
  return e;
}
inline StorageError erase(BlockDevice *d, uint32_t b, uint32_t n) {
  StorageError e = d->erase(b, n);
  if (e == StorageError::STORAGE_ERROR_NONE)
    ESP_LOGI(TAG, "OP E %06X %u", (unsigned) ((first_block(d) + b) * BS), (unsigned) n);
  return e;
}
// Read through the driver and compare with the model's array
inline bool rd_cmp(BlockDevice *d, uint32_t b, uint32_t off, uint32_t len, StorageError *out = nullptr) {
  StorageError e = d->read(b, off, BUF2, len);
  if (out)
    *out = e;
  if (e != StorageError::STORAGE_ERROR_NONE)
    return false;
  const uint32_t ca = (first_block(d) + b) * BS + off;
  return memcmp(BUF2, &norsim::MEM[norsim::mask(ca)], len) == 0;
}
inline bool rd_pat(BlockDevice *d, uint32_t b, uint32_t off, uint32_t len, uint32_t seed) {
  if (d->read(b, off, BUF2, len) != StorageError::STORAGE_ERROR_NONE)
    return false;
  const uint32_t ca = (first_block(d) + b) * BS + off;
  for (uint32_t i = 0; i < len; i++)
    if (BUF2[i] != pat(ca + i, seed))
      return false;
  return true;
}
#define OKE(e) ((e) == StorageError::STORAGE_ERROR_NONE)
#define EQE(e, X) ((e) == StorageError::X)

inline void set_window(uint32_t lo, uint32_t hi, uint32_t lo2 = FS_LO, uint32_t hi2 = FS_HI) {
  norsim::M.win_lo[0] = lo;
  norsim::M.win_hi[0] = hi;
  norsim::M.win_lo[1] = lo2;
  norsim::M.win_hi[1] = hi2;
}

inline void crcs(bool drv) {
  const uint32_t r1lo = 0, r1hi = FS_LO, r2lo = FS_HI, r2hi = norsim::MEM_SIZE;
  const uint32_t m1 = norsim::crc_range(r1lo, r1hi), m2 = norsim::crc_range(r2lo, r2hi);
  ESP_LOGI(TAG, "MEMCRC c%u r1=%08X r2=%08X", (unsigned) CASE, (unsigned) m1, (unsigned) m2);
  R.r1crc = m1;
  R.r2crc = m2;
  if (!drv)
    return;
  const uint32_t t = millis();
  uint32_t d1 = 0, d2 = 0;
  bool ok = true;
  for (uint32_t a = r1lo; a < r1hi; a += 8192) {
    ok &= OKE(NOR->read(a / BS, 0, BUF2, 8192));
    d1 = esp_rom_crc32_le(d1, BUF2, 8192);
  }
  for (uint32_t a = r2lo; a < r2hi; a += 8192) {
    ok &= OKE(NOR->read(a / BS, 0, BUF2, 8192));
    d2 = esp_rom_crc32_le(d2, BUF2, 8192);
  }
  ESP_LOGI(TAG, "DRVCRC c%u r1=%08X r2=%08X ms=%u", (unsigned) CASE, (unsigned) d1, (unsigned) d2,
           (unsigned) (millis() - t));
  res("drv_crc_eq_mem", ok && d1 == m1 && d2 == m2, "");
}

// ---- files ----
inline uint8_t fbyte(int i, uint32_t g, uint32_t j) { return pat(j + (uint32_t) i * 65536u, g * 8u + i); }
inline bool write_file(const char *path, int i, uint32_t g, uint32_t len) {
  auto f = FS->open(path, filesystem::OPEN_WRITE | filesystem::OPEN_CREATE | filesystem::OPEN_TRUNCATE);
  if (!f)
    return false;
  uint32_t done = 0;
  while (done < len) {
    uint32_t n = std::min<uint32_t>(len - done, 1500);
    for (uint32_t k = 0; k < n; k++)
      BUF[k] = fbyte(i, g, done + k);
    if (f.write(BUF, n) != (int32_t) n)
      return false;
    done += n;
  }
  return f.close() == FsError::FS_ERROR_NONE;
}
inline bool check_file(const char *path, int i, uint32_t g, uint32_t len) {
  auto f = FS->open(path, filesystem::OPEN_READ);
  if (!f)
    return false;
  if (f.size() != (int32_t) len)
    return false;
  uint32_t done = 0;
  while (done < len) {
    int32_t n = f.read(BUF2, std::min<uint32_t>(len - done, 2048));
    if (n <= 0)
      return false;
    for (int32_t k = 0; k < n; k++)
      if (BUF2[k] != fbyte(i, g, done + k))
        return false;
    done += n;
  }
  return true;
}
inline void write_a_files() {
  bool ok = true;
  char p[16];
  for (int i = 0; i < 4; i++) {
    snprintf(p, sizeof(p), "/a%d", i);
    ok &= write_file(p, i, 100, 1000u * i + 123u);
  }
  FS->mkdir("/d");
  ok &= write_file("/d/x", 5, 100, 5000);
  res("fs_write_a", ok, "mounted=%d", (int) FS->is_mounted());
}
inline void check_a_files(const char *label) {
  bool ok = true;
  char p[16];
  for (int i = 0; i < 4; i++) {
    snprintf(p, sizeof(p), "/a%d", i);
    ok &= check_file(p, i, 100, 1000u * i + 123u);
  }
  ok &= check_file("/d/x", 5, 100, 5000);
  res(label, ok, "mounted=%d", (int) FS->is_mounted());
}

inline void geom(const char *name, BlockDevice *d, uint32_t want_blocks) {
  const auto &g = d->get_geometry();
  res(name, g.block_count == want_blocks && (want_blocks == 0 || g.block_size == BS), "blocks=%u size=%u flags=%u",
      (unsigned) g.block_count, (unsigned) g.block_size, (unsigned) g.flags);
}

// ---- boot ----
inline void boot(spi::SPIComponent *bus, nor_flash::NorFlash *nor) {
  const esp_reset_reason_t reason = esp_reset_reason();
  const bool sw = reason == ESP_RST_SW;
  const bool crash =
      reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT;
  bool fresh = !(sw || crash) || R.magic != RMAGIC;
  // a flash, EN or USB reset and a power-on start the run on purpose; anything else that wipes it is unexpected
  if (fresh && !sw && !crash && reason != ESP_RST_POWERON && reason != ESP_RST_EXT && reason != ESP_RST_USB)
    unexpected_reset = reason;
  if (fresh) {
    memset(&R, 0, sizeof(R));
    R.magic = RMAGIC;
  }
  crashed = crash;
  if (crash)
    R.crashes++;
  CASE = R.next_case;
  if (CASE > LAST_CASE)
    CASE = LAST_CASE;
  R.next_case = CASE + 1;
  prev_dpd = norsim::P.magic == norsim::MAGIC && norsim::P.dpd;
  prev_ring_pos = norsim::P.ring_pos;
  memcpy(prev_ring, norsim::P.ring, sizeof(prev_ring));
  prev_dpd_ign = norsim::P.dpd_ign_total;
  prev_b9 = norsim::P.b9_total;
  shutdown_handler_err = norsim::install(bus, nor, fresh);
  nor->set_wp_pin(&norsim::WP);
  nor->set_hold_pin(&norsim::HOLD);
  auto &M = norsim::M;
  switch (CASE) {
    case 0:
    case 1:
    case 10:
    case 11:
      M.jedec[0] = 0xC8, M.jedec[1] = 0x40, M.jedec[2] = 0x17;  // GD25Q64
      break;
    case 2:
    case 4:
      M.jedec[0] = 0xEF, M.jedec[1] = 0x40, M.jedec[2] = 0x17;  // W25Q64
      if (CASE == 4)
        M.status_bits = 0x1C;
      break;
    case 3:
      M.jedec[0] = 0xEF, M.jedec[1] = 0x40, M.jedec[2] = 0x17;
      M.busy_until = esp_timer_get_time() + 300000;  // erase still running after the restart
      break;
    case 5:
      M.jedec[0] = 0xEF, M.jedec[1] = 0x40, M.jedec[2] = 0x14;  // W25Q80: 1 MiB
      break;
    case 6:
      M.jedec[0] = 0xC8, M.jedec[1] = 0x40, M.jedec[2] = 0x13;  // GD25Q40: 512 KiB
      break;
    case 7:
      M.jedec[0] = 0xEF, M.jedec[1] = 0x40, M.jedec[2] = 0x19;  // W25Q256: 32 MiB
      break;
    case 8:
      M.absent = true, M.fill = 0x00;
      break;
    case 9:
      M.absent = true, M.fill = 0xFF;
      break;
  }
  set_window(0, 0xFFFFFFFF);
}

inline void boot_report() {
  auto &M = norsim::M;
  ESP_LOGI(TAG, "CASE %u start reason=%d crashes=%u fails_so_far=%u jedec=%02X%02X%02X absent=%d dpd_at_boot=%d",
           (unsigned) CASE, (int) esp_reset_reason(), (unsigned) R.crashes, (unsigned) R.fails, M.jedec[0], M.jedec[1],
           M.jedec[2], (int) M.absent, (int) prev_dpd);
  char buf[200];
  int k = 0;
  for (uint32_t i = 0; i < M.nfirst && i < 8; i++)
    k += snprintf(buf + k, sizeof(buf) - k, " %02X", (unsigned) M.first_cmds[i]);
  buf[k] = 0;
  ESP_LOGI(TAG, "FIRSTCMDS c%u%s (this boot %u cmds)", (unsigned) CASE, buf, (unsigned) M.cmds);
  norsim::log_ring("now_last12", 12);
  if (crashed)  // the case that crashed never logged its own checks
    res("previous_case_no_crash", false, "reason=%d", (int) esp_reset_reason());
  if (unexpected_reset >= 0)
    res("unexpected_reset", false, "reason=%d", unexpected_reset);
  // without the handler the PSRAM image loses dirty cache lines at every restart
  res("shutdown_handler_registered", shutdown_handler_err == ESP_OK, "err=%d", (int) shutdown_handler_err);
  ESP_LOGI(TAG, "PINS wp=%d/%u/%u hold=%d/%u/%u", (int) norsim::WP.level, (unsigned) norsim::WP.setups,
           (unsigned) norsim::WP.writes, (int) norsim::HOLD.level, (unsigned) norsim::HOLD.setups,
           (unsigned) norsim::HOLD.writes);
}

// Logged at the start of the run step: what the previous boot sent last (ring snapshot taken in boot())
inline void prev_report() {
  char buf[300];
  norsim::ring_str(buf, sizeof(buf), prev_ring, prev_ring_pos, 10);
  ESP_LOGI(TAG, "PREVLAST c%u%s dpd_ign_prev_shutdown=%u", (unsigned) CASE, buf,
           (unsigned) (prev_dpd_ign - R.dpd_ign_end));
}

inline void finish_case(bool reboot) {
  norsim::log_counters("end");
  auto &M = norsim::M;
  res("no_busy_violation", M.busy_viol == 0, "busy_viol=%u last=0x%02X", (unsigned) M.busy_viol, M.last_busy_viol_cmd);
  res("no_wel_missing",
      M.wel_missing == 0 && M.page_wrap == 0 && M.partial == 0 && M.bad_len == 0 && M.unknown == 0 && M.too_early == 0,
      "");
  res("no_oob", M.oob == OOB_EXPECTED, "oob=%u expected=%u", (unsigned) M.oob, (unsigned) OOB_EXPECTED);
  R.dpd_ign_end = norsim::P.dpd_ign_total;
  R.ring_end = norsim::P.ring_pos;
  R.b9_end = norsim::P.b9_total;
  ESP_LOGI(TAG, "CASE_END %u fails_this_boot=%u total_fails=%u", (unsigned) CASE, (unsigned) fails_this_boot,
           (unsigned) R.fails);
  if (reboot)
    REBOOT_AT = millis() + 1500;
}

}  // namespace norrun
