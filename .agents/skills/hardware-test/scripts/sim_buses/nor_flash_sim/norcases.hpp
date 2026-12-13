#pragma once
// Boot cases for norrun.hpp; step() runs every 50 ms from an interval.
#include "norrun.hpp"

namespace norrun {

inline void case0() {
  StorageError e;
  geom("geom_chip_8M", NOR, 2048);
  res("flags_needs_erase_not_ro",
      (NOR->get_geometry().flags & storage::BLOCK_FLAG_NEEDS_ERASE) &&
          !(NOR->get_geometry().flags & storage::BLOCK_FLAG_READ_ONLY),
      "");
  geom("geom_p_raw", PRAW, 16);
  geom("geom_p_fs", PFS, 256);
  geom("geom_p_rest_to_end", PREST, 2048 - REST_FIRST);
  // A: first block
  bool ok = OKE(erase(NOR, 0, 1)) && OKE(prog(NOR, 0, 0, 4096, 1));
  res("first_block", ok && rd_pat(NOR, 0, 0, 4096, 1) && rd_cmp(NOR, 0, 0, 4096), "");
  // B: middle block, unaligned, page crossing, single bytes
  ok = OKE(erase(NOR, 1024, 1)) && OKE(prog(NOR, 1024, 100, 300, 2)) && OKE(prog(NOR, 1024, 1000, 1, 3)) &&
       OKE(prog(NOR, 1024, 4095, 1, 4));
  bool okp = rd_pat(NOR, 1024, 100, 300, 2) && rd_pat(NOR, 1024, 1000, 1, 3) && rd_pat(NOR, 1024, 4095, 1, 4);
  e = NOR->read(1024, 0, BUF2, 100);
  bool ff = OKE(e);
  for (int i = 0; i < 100; i++)
    ff &= BUF2[i] == 0xFF;
  res("middle_block_unaligned_page_cross", ok && okp && ff && rd_cmp(NOR, 1024, 0, 4096), "");
  // C: last two blocks, a write across the block boundary and to the end of the chip
  ok = OKE(erase(NOR, 2046, 2)) && OKE(prog(NOR, 2046, 4000, 200, 5)) && OKE(prog(NOR, 2047, 104, 3992, 6));
  okp = rd_pat(NOR, 2046, 4000, 200, 5) && rd_pat(NOR, 2047, 104, 3992, 6);
  res("last_block_cross_boundary_to_end", ok && okp && rd_cmp(NOR, 2046, 0, 8192) && rd_cmp(NOR, 2047, 4090, 6), "");
  // D: program only clears bits, no hidden erase
  ok = OKE(prog(NOR, 0, 10, 4, 0, 0x0F));
  e = NOR->read(0, 8, BUF2, 8);
  bool andok = OKE(e);
  for (uint32_t i = 0; i < 8; i++) {
    uint8_t want = pat(8 + i, 1);
    if (i >= 2 && i < 6)
      want &= 0x0F;
    andok &= BUF2[i] == want;
  }
  res("program_ands_bits", ok && andok, "");
  // E: out of range refused with no bus traffic
  StorageError e1 = NOR->erase(2048, 1);
  StorageError e2 = NOR->read(2047, 4000, BUF2, 200);
  StorageError e3 = NOR->program(2047, 4086, BUF, 20);
  res("chip_out_of_range_refused",
      EQE(e1, STORAGE_ERROR_INVALID) && EQE(e2, STORAGE_ERROR_INVALID) && EQE(e3, STORAGE_ERROR_INVALID), "%s %s %s",
      err(e1), err(e2), err(e3));
  // F: long unaligned program over 32 pages and a block boundary, read longer than one 4 KiB chunk
  ok = OKE(erase(NOR, 1500, 2)) && OKE(prog(NOR, 1500, 37, 8000, 7));
  res("long_program_8000", ok && rd_pat(NOR, 1500, 37, 8000, 7) && rd_cmp(NOR, 1500, 0, 8192), "");
  // G: partitions; writes must stay in the partition (and p_fs, for the file log)
  set_window(RAW_FIRST * BS, FS_LO);
  ok = OKE(erase(PRAW, 15, 1)) && OKE(prog(PRAW, 15, 0, 4096, 8));
  res("p_raw_last_block", ok && rd_pat(PRAW, 15, 0, 4096, 8) && rd_cmp(PRAW, 15, 0, 4096), "");
  e1 = PRAW->erase(16, 1);
  e2 = PRAW->read(15, 4000, BUF2, 200);
  e3 = PRAW->program(16, 0, BUF, 1);
  res("p_raw_out_of_range_refused",
      EQE(e1, STORAGE_ERROR_INVALID) && EQE(e2, STORAGE_ERROR_INVALID) && EQE(e3, STORAGE_ERROR_INVALID), "%s %s %s",
      err(e1), err(e2), err(e3));
  set_window(REST_FIRST * BS, 0xFFFFFFFF);
  ok = OKE(erase(PREST, 0, 1)) && OKE(prog(PREST, 0, 0, 512, 9)) && OKE(erase(PREST, 1775, 1)) &&
       OKE(prog(PREST, 1775, 3000, 1096, 10));
  res("p_rest_first_and_last", ok && rd_pat(PREST, 0, 0, 512, 9) && rd_pat(PREST, 1775, 3000, 1096, 10), "");
  e1 = PREST->erase(1776, 1);
  res("p_rest_out_of_range_refused", EQE(e1, STORAGE_ERROR_INVALID), "%s", err(e1));
  // positive control for the window counter: an erase in p_raw while only p_rest/p_fs are allowed
  const uint32_t o0 = norsim::M.oob;
  erase(PRAW, 14, 1);
  OOB_EXPECTED = 1;
  res("oob_counter_control", norsim::M.oob == o0 + 1, "");
  set_window(0, 0);  // from here only p_fs may be written
  // H: files on littlefs
  write_a_files();
  check_a_files("fs_read_a");
  StorageError se = NOR->sync();
  res("sync_before_crc", OKE(se), "%s", err(se));
  crcs(true);
}

inline void case1_start() {
  check_a_files("fs_a_after_reboot");
  const uint32_t k1 = norsim::crc_range(0, FS_LO), k2 = norsim::crc_range(FS_HI, norsim::MEM_SIZE);
  res("crc_kept_over_reboot", k1 == R.r1crc && k2 == R.r2crc, "now %08X %08X before %08X %08X", (unsigned) k1,
      (unsigned) k2, (unsigned) R.r1crc, (unsigned) R.r2crc);
  set_window(REST_FIRST * BS, 0xFFFFFFFF);
  auto &M = norsim::M;
  // slow: 3x the typical times
  M.time_scale_pct = 300;
  uint32_t t = millis();
  bool ok = OKE(erase(PREST, 100, 2)) && OKE(prog(PREST, 100, 0, 8192, 11));
  StorageError e = PREST->sync();
  res("slow_3x_typical", ok && OKE(e) && rd_pat(PREST, 100, 0, 8192, 11), "ms=%u", (unsigned) (millis() - t));
  M.time_scale_pct = 100;
  // erase at 3x the W25Q64 maximum (400 ms): 1.2 s, under the driver's 2 s limit
  M.override_erase_us = 1200000;
  ok = OKE(erase(PREST, 102, 1));
  t = millis();
  e = PREST->sync();
  const uint32_t ms_erase = millis() - t;
  M.override_erase_us = 0;
  res("slow_erase_1200ms", ok && OKE(e), "sync=%s ms=%u", err(e), (unsigned) ms_erase);
  // page program at 3x the maximum (3 ms): 9 ms, under 20 ms
  M.override_page_us = 9000;
  ok = OKE(prog(PREST, 102, 0, 256, 12));
  t = millis();
  e = PREST->sync();
  const uint32_t ms9 = millis() - t;
  res("slow_program_9ms", ok && OKE(e) && rd_pat(PREST, 102, 0, 256, 12), "ms=%u", (unsigned) ms9);
  // finite but past the driver's 20 ms program limit: timeout reported, then recovery
  M.override_page_us = 30000;
  ok = OKE(prog(PREST, 102, 256, 256, 13));
  t = millis();
  StorageError e1 = PREST->sync();
  const uint32_t ms1 = millis() - t;
  delay(15);
  StorageError e2 = PREST->sync();
  M.override_page_us = 0;
  res("program_30ms_timeout_then_recovers",
      ok && EQE(e1, STORAGE_ERROR_TIMEOUT) && OKE(e2) && rd_pat(PREST, 102, 256, 256, 13), "first=%s %ums second=%s",
      err(e1), (unsigned) ms1, err(e2));
  // stuck forever after a program
  ok = OKE(erase(PREST, 103, 1)) && OKE(PREST->sync());
  M.stuck_next = true;
  ok &= OKE(prog(PREST, 103, 0, 16, 14));
  const uint32_t viol0 = M.busy_viol;
  t = millis();
  StorageError r1 = PREST->read(103, 0, BUF2, 16);
  uint32_t m1 = millis() - t;
  t = millis();
  StorageError r2 = PREST->sync();
  uint32_t m2 = millis() - t;
  t = millis();
  StorageError r3 = PREST->program(104, 0, BUF, 16);
  uint32_t m3 = millis() - t;
  t = millis();
  StorageError r4 = PREST->erase(105, 1);
  uint32_t m4 = millis() - t;
  t = millis();
  StorageError r5 = NOR->read(0, 0, BUF2, 16);
  uint32_t m5 = millis() - t;
  res("stuck_reports_timeout",
      ok && EQE(r1, STORAGE_ERROR_TIMEOUT) && EQE(r2, STORAGE_ERROR_TIMEOUT) && EQE(r3, STORAGE_ERROR_TIMEOUT) &&
          EQE(r4, STORAGE_ERROR_TIMEOUT) && EQE(r5, STORAGE_ERROR_TIMEOUT) && M.busy_viol == viol0,
      "read=%s/%u sync=%s/%u prog=%s/%u erase=%s/%u chipread=%s/%u", err(r1), (unsigned) m1, err(r2), (unsigned) m2,
      err(r3), (unsigned) m3, err(r4), (unsigned) m4, err(r5), (unsigned) m5);
  t = millis();
  bool fw = write_file("/stuck", 7, 1, 3000);
  res("fs_write_while_stuck_fails_fast", !fw && millis() - t < 2000, "ms=%u", (unsigned) (millis() - t));
  set_window(0, 0);
}

inline void case1_after_stuck() {
  auto &M = norsim::M;
  M.stuck = false;
  set_window(REST_FIRST * BS, 0xFFFFFFFF);
  StorageError e = PREST->sync();
  res("stuck_cleared_recovers", OKE(e) && rd_pat(PREST, 103, 0, 16, 14), "%s", err(e));
  set_window(0, 0);
  bool fw = write_file("/after", 6, 2, 3000) && check_file("/after", 6, 2, 3000);
  res("fs_works_after_stuck", fw, "mounted=%d err=%s", (int) FS->is_mounted(), ferr(FS->last_error()));
  if (!fw) {
    FsError m = FS->mount();
    bool fw2 = write_file("/after", 6, 2, 3000) && check_file("/after", 6, 2, 3000);
    res("fs_works_after_remount", fw2, "mount=%s", ferr(m));
  }
  check_a_files("fs_a_after_stuck");
  StorageError se = NOR->sync();
  res("sync_before_crc", OKE(se), "%s", err(se));
  crcs(false);
}

inline void case2() {
  check_a_files("fs_a_c2");
  set_window(REST_FIRST * BS, 0xFFFFFFFF);
  norsim::M.stuck_next = true;
  bool ok = OKE(erase(PREST, 110, 1));
  res("erase_started_then_stuck", ok, "");
  ESP_LOGI(TAG, "SHUTDOWN_WITH_STUCK_ERASE t=%u", (unsigned) millis());
}

inline void case4() {
  const auto &g = NOR->get_geometry();
  res("protected_read_only", (g.flags & storage::BLOCK_FLAG_READ_ONLY) != 0, "flags=%u", (unsigned) g.flags);
  res("protected_part_read_only", (PREST->get_geometry().flags & storage::BLOCK_FLAG_READ_ONLY) != 0, "");
  auto &M = norsim::M;
  const uint32_t p0 = M.programs, e0 = M.erases, w0 = M.wren;
  StorageError e1 = NOR->program(1000, 0, BUF, 16);
  StorageError e2 = NOR->erase(1000, 1);
  StorageError e3 = PREST->erase(10, 1);
  res("protected_writes_refused",
      EQE(e1, STORAGE_ERROR_READ_ONLY) && EQE(e2, STORAGE_ERROR_READ_ONLY) && EQE(e3, STORAGE_ERROR_READ_ONLY) &&
          M.programs == p0 && M.erases == e0 && M.wren == w0,
      "%s %s %s", err(e1), err(e2), err(e3));
  check_a_files("fs_a_read_only_chip");
  bool fw = write_file("/ro", 1, 1, 10);
  res("fs_write_on_read_only_fails", !fw && M.prot_refused == 0, "prot_refused=%u", (unsigned) M.prot_refused);
}

inline void case_small(uint32_t blocks) {
  geom("geom_chip_small", NOR, blocks);
  geom("p_raw_fits", PRAW, 16);
  geom("p_fs_no_media", PFS, 0);
  geom("p_rest_no_media", PREST, 0);
  res("fs_not_mounted", !FS->is_mounted(), "");
  StorageError e1 = PFS->read(0, 0, BUF2, 16);
  StorageError e2 = PREST->erase(0, 1);
  res("no_media_calls_refused", EQE(e1, STORAGE_ERROR_NO_MEDIA) && EQE(e2, STORAGE_ERROR_NO_MEDIA), "%s %s", err(e1),
      err(e2));
  auto f = FS->open("/a0", filesystem::OPEN_READ);
  res("fs_open_fails_cleanly", !f, "%s", ferr(FS->last_error()));
  res("p_raw_read", rd_cmp(PRAW, 15, 0, 4096), "");
}

inline void case7() {
  geom("geom_32M_capped_16M", NOR, 4096);
  geom("p_rest_to_16M", PREST, 4096 - REST_FIRST);
  const uint32_t r0 = norsim::P.ring_pos;
  StorageError e = NOR->read(4095, 4080, BUF2, 16);
  const auto &r = norsim::P.ring[(norsim::P.ring_pos - 1) % 32];
  res("read_last_16M_block", OKE(e) && r.cmd == 0x0B && r.addr == 0xFFFFF0, "%s cmd=%02X addr=%06X ring+%u", err(e),
      r.cmd, (unsigned) r.addr, (unsigned) (norsim::P.ring_pos - r0));
  check_a_files("fs_a_32M_chip");
}

inline void case_absent() {
  geom("absent_no_media", NOR, 0);
  res("absent_failed", NOR->is_failed(), "");
  geom("absent_p_raw", PRAW, 0);
  geom("absent_p_fs", PFS, 0);
  res("absent_fs_not_mounted", !FS->is_mounted(), "");
  StorageError e1 = NOR->read(0, 0, BUF2, 16);
  StorageError e2 = PRAW->program(0, 0, BUF, 16);
  res("absent_calls_refused", EQE(e1, STORAGE_ERROR_NO_MEDIA) && EQE(e2, STORAGE_ERROR_NO_MEDIA), "%s %s", err(e1),
      err(e2));
}

// ---- soak ----
uint32_t soak_iter = 0, soak_wfail = 0, soak_vfail = 0, soak_verified = 0, soak_last_report = 0;
inline void soak_path(char *p, int i) { snprintf(p, 16, "/s%d", i); }
inline void soak_step() {
  char p[16];
  const uint32_t r = xs();
  const int i = r % NFILES;
  soak_path(p, i);
  const uint32_t op = (r >> 8) % 10;
  if (op < 7 || R.len[i] == 0) {
    const uint32_t g = R.gen[i] + 1;
    const uint32_t len = 1 + (xs() % 6000);
    if (write_file(p, i, g, len)) {
      R.gen[i] = g;
      R.len[i] = len;
    } else {
      soak_wfail++;
      ESP_LOGW(TAG, "SOAK write fail %s err=%s", p, ferr(FS->last_error()));
    }
  } else if (op == 7) {
    if (FS->remove(p) == FsError::FS_ERROR_NONE) {
      R.len[i] = 0, R.gen[i]++;
    } else {
      soak_wfail++;  // the file exists here, so any error counts
      ESP_LOGW(TAG, "SOAK remove fail %s err=%s", p, ferr(FS->last_error()));
    }
  } else {
    if (R.len[i] != 0) {
      soak_verified++;
      if (!check_file(p, i, R.gen[i], R.len[i])) {
        soak_vfail++;
        ESP_LOGW(TAG, "SOAK verify fail %s gen=%u len=%u", p, (unsigned) R.gen[i], (unsigned) R.len[i]);
      }
    }
  }
  soak_iter++;
}
inline bool soak_verify_all(const char *label) {
  char p[16];
  int bad = 0, present = 0;
  for (int i = 0; i < NFILES; i++) {
    soak_path(p, i);
    if (R.len[i] == 0) {
      filesystem::FileInfo fi;
      if (FS->stat(p, fi) != FsError::FS_ERROR_NOT_FOUND)
        bad++;
      continue;
    }
    present++;
    if (!check_file(p, i, R.gen[i], R.len[i]))
      bad++;
  }
  res(label, bad == 0, "files=%d bad=%d", present, bad);
  return bad == 0;
}

inline void log_file_report() {
  filesystem::FileInfo a, b;
  FsError ea = FS->stat("/esphome.log", a);
  FsError eb = FS->stat("/esphome.log.1", b);
  ESP_LOGI(TAG, "LOGFILE cur=%s/%u prev=%s/%u", ferr(ea), (unsigned) a.size, ferr(eb), (unsigned) b.size);
  // last bytes of the current log
  auto f = FS->open("/esphome.log", filesystem::OPEN_READ);
  if (f) {
    int32_t sz = f.size();
    f.seek(sz > 300 ? sz - 300 : 0);
    int32_t n = f.read(BUF2, 300);
    if (n > 0) {
      BUF2[n] = 0;
      for (int32_t k = 0; k < n; k++)
        if (BUF2[k] == '\n')
          BUF2[k] = '|';
      ESP_LOGI(TAG, "LOGTAIL %s", (const char *) BUF2);
    }
  }
  uint64_t tot = 0, fr = 0;
  FS->space(tot, fr);
  ESP_LOGI(TAG, "FSSPACE total=%u free=%u", (unsigned) tot, (unsigned) fr);
  res("file_log_written", ea == FsError::FS_ERROR_NONE && a.size > 0, "");
}

uint32_t stuck_at = 0;
inline void step() {
  const uint32_t now = millis();
  if (REBOOT_AT != 0) {
    if ((int32_t) (now - REBOOT_AT) >= 0) {
      REBOOT_AT = 0;
      App.safe_reboot();
    }
    return;
  }
  if (STEP == 0) {
    if (now < 4000)  // USB console reconnect
      return;
    STEP = 1;
    T0 = now;
    boot_report();
    prev_report();
    if (CASE == 0) {
      res("fresh_first_cmd_ab", norsim::M.first_cmds[0] == 0xAB, "");
    } else if (CASE == 1 || CASE == 2 || CASE == 10 || CASE == 11 || CASE == 4 || CASE == 5 || CASE == 6 || CASE == 7) {
      res("dpd_at_boot_then_ab_first", prev_dpd && norsim::M.first_cmds[0] == 0xAB && norsim::M.dpd_ign == 0,
          "prev_dpd=%d first=%02X dpd_ign=%u", (int) prev_dpd, (unsigned) norsim::M.first_cmds[0],
          (unsigned) norsim::M.dpd_ign);
    } else if (CASE == 3) {
      // a B9 sent while the erase was stuck is ignored by the model, so look for it in the previous boot's ring
      uint32_t b9 = 0;
      for (uint32_t i = prev_ring_pos - R.ring_end > 32 ? prev_ring_pos - 32 : R.ring_end; i != prev_ring_pos; i++)
        b9 += prev_ring[i % 32].cmd == 0xB9;
      res("no_b9_after_stuck_shutdown", !prev_dpd && b9 == 0, "prev_dpd=%d b9=%u", (int) prev_dpd, (unsigned) b9);
      res("busy_at_boot_waits", norsim::M.busy_viol == 0 && NOR->has_media() && norsim::M.jedec_reads >= 1,
          "busy_viol=%u busy_viol_ab=%u rdsr=%u", (unsigned) norsim::M.busy_viol, (unsigned) norsim::M.busy_viol_ab,
          (unsigned) norsim::M.rdsr);
    }
    if (CASE >= 1 && CASE != 3)
      res("no_cmds_after_b9_prev_shutdown", prev_dpd_ign == R.dpd_ign_end, "ignored=%u",
          (unsigned) (prev_dpd_ign - R.dpd_ign_end));
    if (CASE <= 7 || CASE >= 10)
      res("wp_hold_high", norsim::WP.level && norsim::HOLD.level && norsim::WP.setups && norsim::HOLD.setups, "");
    return;
  }
  switch (CASE) {
    case 0:
      if (STEP == 1) {
        case0();
        STEP = 2;
        finish_case(true);
      }
      break;
    case 1:
      if (STEP == 1) {
        case1_start();
        stuck_at = millis();  // case1_start() itself takes seconds
        STEP = 2;
      } else if (STEP == 2 && now - stuck_at > 10000) {
        // the main loop ran 10 s against a stuck chip, with the file log writing
        ESP_LOGI(TAG, "STUCK loop ran %u ms, rdsr=%u", (unsigned) (now - stuck_at), (unsigned) norsim::M.rdsr);
        case1_after_stuck();
        STEP = 3;
        finish_case(true);
      }
      break;
    case 2:
      if (STEP == 1) {
        case2();
        STEP = 2;
        finish_case(true);
      }
      break;
    case 3:
      if (STEP == 1) {
        check_a_files("fs_a_after_busy_boot");
        crcs(false);
        STEP = 2;
        finish_case(true);
      }
      break;
    case 4:
      if (STEP == 1) {
        case4();
        STEP = 2;
        finish_case(true);
      }
      break;
    case 5:
    case 6:
      if (STEP == 1) {
        case_small(CASE == 5 ? 256 : 128);
        STEP = 2;
        finish_case(true);
      }
      break;
    case 7:
      if (STEP == 1) {
        case7();
        STEP = 2;
        finish_case(true);
      }
      break;
    case 8:
    case 9:
      if (STEP == 1) {
        case_absent();
        STEP = 2;
        finish_case(true);
      }
      break;
    case 10:
      if (STEP == 1) {
        rng = 0xC0FFEE11;
        set_window(0, 0);
        check_a_files("fs_a_before_soak");
        STEP = 2;
        soak_last_report = now;
      } else if (STEP == 2) {
        soak_step();
        if (now - soak_last_report >= 30000) {
          soak_last_report = now;
          ESP_LOGI(TAG, "SOAK t=%us iter=%u wfail=%u vfail=%u verified=%u busy_viol=%u oob=%u",
                   (unsigned) ((now - T0) / 1000), (unsigned) soak_iter, (unsigned) soak_wfail, (unsigned) soak_vfail,
                   (unsigned) soak_verified, (unsigned) norsim::M.busy_viol, (unsigned) norsim::M.oob);
        }
        if (now - T0 >= NORRUN_SOAK_MS) {
          res("soak_no_failures", soak_wfail == 0 && soak_vfail == 0, "iter=%u verified=%u wfail=%u vfail=%u",
              (unsigned) soak_iter, (unsigned) soak_verified, (unsigned) soak_wfail, (unsigned) soak_vfail);
          soak_verify_all("soak_final_verify");
          log_file_report();
          STEP = 3;
          finish_case(true);
        }
      }
      break;
    case 11:
      if (STEP == 1) {
        soak_verify_all("soak_files_after_reboot");
        check_a_files("fs_a_final");
        log_file_report();
        crcs(true);
        finish_case(false);
        ESP_LOGI(TAG, "ALLDONE crashes=%u total_fails=%u", (unsigned) R.crashes, (unsigned) R.fails);
        STEP = 2;
      } else if (STEP == 2 && now - T0 > 20000) {
        ESP_LOGI(TAG, "ALLDONE crashes=%u total_fails=%u", (unsigned) R.crashes, (unsigned) R.fails);
        T0 = now;
      }
      break;
  }
}

}  // namespace norrun
