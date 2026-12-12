#pragma once
#include <array>
#include <cinttypes>
#include <cstring>
#include <esp_partition.h>
#include <nvs.h>
#include <nvs_flash.h>
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#include "esphome/core/application.h"
#include "esphome/components/esp32/preferences.h"

static constexpr const char *NVSDBG = "nvsdbg";

// Stats, esphome namespace listing, metadata and raw page headers of the NVS partition.
inline void nvsdbg_dump(const char *label, bool list) {
  nvs_stats_t st{};
  nvs_get_stats(nullptr, &st);
  ESP_LOGI(NVSDBG, "[%s] stats used=%u free=%u avail=%u total=%u ns=%u", label, (unsigned) st.used_entries,
           (unsigned) st.free_entries, (unsigned) st.available_entries, (unsigned) st.total_entries,
           (unsigned) st.namespace_count);
  nvs_iterator_t it = nullptr;
  esp_err_t err = nvs_entry_find(NVS_DEFAULT_PART_NAME, nullptr, NVS_TYPE_ANY, &it);
  int n_u64 = 0, n_blob = 0, n_other = 0, n_foreign = 0;
  while (err == ESP_OK) {
    nvs_entry_info_t info;
    nvs_entry_info(it, &info);
    if (strcmp(info.namespace_name, "esphome") != 0) {
      n_foreign++;
      if (list)
        ESP_LOGI(NVSDBG, "  other ns=%s key=%s type=0x%02x", info.namespace_name, info.key, info.type);
    } else {
      if (info.type == NVS_TYPE_U64)
        n_u64++;
      else if (info.type == NVS_TYPE_BLOB)
        n_blob++;
      else
        n_other++;
      if (list)
        ESP_LOGI(NVSDBG, "  key=%-14s type=%s", info.key,
                 info.type == NVS_TYPE_U64 ? "U64" : (info.type == NVS_TYPE_BLOB ? "BLOB" : "OTHER"));
    }
    err = nvs_entry_next(&it);
  }
  nvs_release_iterator(it);
  nvs_handle_t h;
  char meta[24] = "absent";
  if (nvs_open("esphome", NVS_READONLY, &h) == ESP_OK) {
    uint64_t m;
    if (nvs_get_u64(h, "metadata", &m) == ESP_OK)
      snprintf(meta, sizeof(meta), "format=%u", (unsigned) (m & 0xff));
    nvs_close(h);
  }
  ESP_LOGI(NVSDBG, "[%s] esphome ns: u64=%d blob=%d other=%d; other ns keys=%d; metadata %s", label, n_u64, n_blob,
           n_other, n_foreign, meta);
  const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, nullptr);
  if (p == nullptr)
    return;
  uint32_t max_seq = 0, tot_w = 0, tot_e = 0, active_used = 0;
  int pages = p->size / 4096, n_full = 0, n_empty = 0;
  for (int i = 0; i < pages; i++) {
    uint8_t hdr[64];
    esp_partition_read(p, i * 4096, hdr, sizeof(hdr));
    uint32_t state, seq;
    memcpy(&state, hdr, 4);
    memcpy(&seq, hdr + 4, 4);
    uint32_t w = 0, e = 0;
    for (int k = 0; k < 126; k++) {
      uint8_t s = (hdr[32 + k / 4] >> ((k % 4) * 2)) & 3;
      if (s == 2)
        w++;
      else if (s == 0)
        e++;
    }
    if (state == 0xffffffff) {
      n_empty++;
      continue;
    }
    if (state == 0xfffffffc)
      n_full++;
    if (state == 0xfffffffe)
      active_used = w + e;
    if (seq > max_seq)
      max_seq = seq;
    tot_w += w;
    tot_e += e;
    if (list)
      ESP_LOGI(NVSDBG, "  page %d state=%08" PRIx32 " seq=%" PRIu32 " written=%" PRIu32 " erased=%" PRIu32, i, state,
               seq, w, e);
  }
  // Every page that became active consumed 126 entries; the active one consumed active_used so far.
  ESP_LOGI(NVSDBG,
           "[%s] pages=%d full=%d empty=%d max_seq=%" PRIu32 " written=%" PRIu32 " erased=%" PRIu32
           " consumed~%" PRIu32,
           label, pages, n_full, n_empty, max_seq, tot_w, tot_e, max_seq * 126 + active_used);
}

inline void nvsdbg_set_meta(uint8_t fmt) {
  nvs_handle_t h;
  if (nvs_open("esphome", NVS_READWRITE, &h) != ESP_OK)
    return;
  uint64_t m = fmt;
  esp_err_t err = nvs_set_u64(h, "metadata", m);
  nvs_commit(h);
  nvs_close(h);
  ESP_LOGI(NVSDBG, "metadata set to format=%u: %s", fmt, esp_err_to_name(err));
}

// Adds 4-byte preferences one by one until a sync fails.
inline void nvsdbg_fill() {
  auto *prefs = esphome::esp32::get_preferences();
  uint32_t i = 0;
  for (; i < 20000; i++) {
    esphome::esp32::ESP32PreferenceBackend b;
    b.nvs_handle = prefs->nvs_handle;
    b.key = 0x5E000000U + i;
    b.save(reinterpret_cast<const uint8_t *>(&i), sizeof(i));
    if (!prefs->sync())
      break;
    esphome::App.feed_wdt();
    if (i % 1000 == 999)
      ESP_LOGI(NVSDBG, "fill: %" PRIu32 " so far", i + 1);
  }
  ESP_LOGI(NVSDBG, "fill: %" PRIu32 " extra 4-byte prefs stored before a sync failed", i);
  nvsdbg_dump("after-fill", false);
}
