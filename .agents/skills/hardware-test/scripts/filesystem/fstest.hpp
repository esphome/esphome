#pragma once
// Bench harness for the filesystem base class (esphome#23430). Runs on the main loop from on_boot lambdas.
#include <cinttypes>
#include <cstring>
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/components/filesystem/filesystem.h"
#include "esphome/components/swapdisk/swapdisk.h"
#include "esphome/components/fakefs/fakefs.h"

#ifdef USE_ESP8266
#include <Esp.h>
static volatile uint32_t g_fst_allocs = 0;
extern "C" void *__real_malloc(size_t n);             // NOLINT
extern "C" void *__real_calloc(size_t n, size_t s);   // NOLINT
extern "C" void *__real_realloc(void *p, size_t n);   // NOLINT
extern "C" void *IRAM_ATTR __wrap_malloc(size_t n) {  // NOLINT; in flash it crash-loops
  g_fst_allocs = g_fst_allocs + 1;
  return __real_malloc(n);
}
extern "C" void *IRAM_ATTR __wrap_calloc(size_t n, size_t s) {  // NOLINT
  g_fst_allocs = g_fst_allocs + 1;
  return __real_calloc(n, s);
}
extern "C" void *IRAM_ATTR __wrap_realloc(void *p, size_t n) {  // NOLINT
  g_fst_allocs = g_fst_allocs + 1;
  return __real_realloc(p, n);
}
static uint32_t fst_allocs() { return g_fst_allocs; }
static uint32_t fst_free() { return ESP.getFreeHeap(); }
#elif defined(USE_ESP32)
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
static volatile uint32_t g_fst_allocs = 0;
static TaskHandle_t g_fst_task = nullptr;
extern "C" void esp_heap_trace_alloc_hook(void *ptr, size_t size, uint32_t caps) {
  if (g_fst_task != nullptr && xTaskGetCurrentTaskHandle() == g_fst_task)
    g_fst_allocs = g_fst_allocs + 1;
}
static uint32_t fst_allocs() { return g_fst_allocs; }
static uint32_t fst_free() { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL); }
#else
#define FST_NO_ALLOC_COUNT  // host: no allocation counter, heap() checks only the cycles
static uint32_t fst_allocs() { return 0; }
static uint32_t fst_free() { return 0; }
#endif

namespace fstest {
using namespace esphome;
using namespace esphome::filesystem;
using esphome::swapdisk::SwapDisk;
using esphome::fakefs::FakeFs;
static const char *const TAG = "fstest";
static uint32_t g_pass = 0, g_fail = 0;
static uint8_t g_buf[1100];
static uint8_t g_rd[1100];

#define FSCHECK(cond, ...) \
  do { \
    if (cond) { \
      g_pass++; \
    } else { \
      g_fail++; \
      ESP_LOGE(TAG, "FAIL line %d: " #cond, __LINE__); \
      ESP_LOGE(TAG, __VA_ARGS__); \
    } \
  } while (0)

static const char *en(FsError e) { return LOG_STR_ARG(fs_error_to_string(e)); }
static const char *en32(int32_t v) { return v < 0 ? en(static_cast<FsError>(v)) : "ok"; }

static void fill(uint32_t seed, uint32_t n) {
  for (uint32_t i = 0; i < n; i++)
    g_buf[i] = static_cast<uint8_t>((i * 31 + seed * 7 + (i >> 8)) & 0xFF);
}

void summary(const char *what) {
  ESP_LOGI(TAG, "SUMMARY %s pass=%u fail=%u", what, (unsigned) g_pass, (unsigned) g_fail);
}

void basic(Filesystem *fs, const char *t) {
  ESP_LOGI(TAG, "== basic %s mounted=%d", t, fs->is_mounted());
  FSCHECK(fs->is_mounted(), "%s not mounted at boot", t);
  fs->remove("/a.bin");
  fill(1, 1000);
  {
    File f = fs->open("/a.bin", OPEN_WRITE | OPEN_READ | OPEN_CREATE | OPEN_TRUNCATE);
    FSCHECK(f.is_open(), "%s open create: %s", t, en(fs->last_error()));
    int32_t w = f.write(g_buf, 1000);
    FSCHECK(w == 1000, "%s write %d", t, (int) w);
    FSCHECK(f.tell() == 1000, "%s tell %d", t, (int) f.tell());
    FSCHECK(f.size() == 1000, "%s size %d", t, (int) f.size());
    FSCHECK(f.seek(100) == 100, "%s seek set", t);
    int32_t r = f.read(g_rd, 50);
    FSCHECK(r == 50 && memcmp(g_rd, g_buf + 100, 50) == 0, "%s read at 100: %d", t, (int) r);
    FSCHECK(f.seek(-10, Whence::WHENCE_END) == 990, "%s seek end %d", t, (int) f.tell());
    FSCHECK(f.seek(5, Whence::WHENCE_CURRENT) == 995, "%s seek cur %d", t, (int) f.tell());
    r = f.read(g_rd, 100);
    FSCHECK(r == 5 && memcmp(g_rd, g_buf + 995, 5) == 0, "%s read tail %d", t, (int) r);
    FSCHECK(f.read(g_rd, 10) == 0, "%s read at eof", t);
    FSCHECK(f.sync() == FsError::FS_ERROR_NONE, "%s sync", t);
    FSCHECK(f.seek(500) == 500, "%s seek 500", t);
    FSCHECK(f.truncate() == FsError::FS_ERROR_NONE, "%s truncate", t);
    FSCHECK(f.size() == 500, "%s size after truncate %d", t, (int) f.size());
    FSCHECK(f.close() == FsError::FS_ERROR_NONE, "%s close", t);
    FSCHECK(!f.is_open(), "%s is_open after close", t);
    FSCHECK(f.write(g_buf, 1) == static_cast<int32_t>(FsError::FS_ERROR_CLOSED), "%s write after close", t);
  }
  {
    File f = fs->open("/a.bin", OPEN_READ);
    FSCHECK(f.is_open(), "%s reopen: %s", t, en(fs->last_error()));
    FSCHECK(f.size() == 500, "%s reopened size %d", t, (int) f.size());
    memset(g_rd, 0, sizeof(g_rd));
    int32_t r = f.read(g_rd, 1000);
    FSCHECK(r == 500 && memcmp(g_rd, g_buf, 500) == 0, "%s reopened read %d", t, (int) r);
    const int32_t ro = f.write(g_buf, 1);
    FSCHECK(ro < 0, "%s write on read-only handle returned %d", t, (int) ro);
  }
  {
    File f = fs->open("/a.bin", OPEN_WRITE | OPEN_APPEND);
    FSCHECK(f.is_open() && f.tell() == 500, "%s append pos %d", t, (int) f.tell());
    f.write("0123456789", 10);
  }  // closed by the destructor
  FileInfo info;
  FSCHECK(fs->stat("/a.bin", info) == FsError::FS_ERROR_NONE && info.size == 510 && !info.is_dir, "%s stat size %u", t,
          (unsigned) info.size);
  {
    File f = fs->open("/a.bin", OPEN_WRITE | OPEN_CREATE | OPEN_EXCLUSIVE);
    FSCHECK(!f.is_open() && fs->last_error() == FsError::FS_ERROR_EXISTS, "%s exclusive: %s", t, en(fs->last_error()));
    File g = fs->open("/missing.bin", OPEN_READ);
    FSCHECK(!g.is_open() && fs->last_error() == FsError::FS_ERROR_NOT_FOUND, "%s missing: %s", t, en(fs->last_error()));
    File h = fs->open("/a.bin", 0);
    FSCHECK(!h.is_open() && fs->last_error() == FsError::FS_ERROR_INVALID, "%s no flags: %s", t, en(fs->last_error()));
    FSCHECK(h.read(g_rd, 1) == static_cast<int32_t>(FsError::FS_ERROR_CLOSED), "%s read default handle", t);
  }
  // Move keeps the handle
  {
    File f = fs->open("/a.bin", OPEN_READ);
    File g = std::move(f);
    FSCHECK(!f.is_open() && g.is_open() && g.size() == 510, "%s move", t);
  }
  FSCHECK(fs->rename("/a.bin", "/b.bin") == FsError::FS_ERROR_NONE, "%s rename: %s", t, en(fs->last_error()));
  FSCHECK(fs->stat("/a.bin", info) == FsError::FS_ERROR_NOT_FOUND, "%s old name gone", t);
  int entries = 0;
  bool seen_b = false;
  {
    Dir d = fs->open_dir("/");
    FSCHECK(d.is_open(), "%s open_dir: %s", t, en(fs->last_error()));
    char name[32];
    FsError e;
    while ((e = d.read_next(info, name, sizeof(name))) == FsError::FS_ERROR_NONE) {
      entries++;
      ESP_LOGI(TAG, "  %s dir entry '%s' size=%u dir=%d", t, name, (unsigned) info.size, info.is_dir);
      if (strcasecmp(name, "b.bin") == 0 && info.size == 510)
        seen_b = true;
    }
    FSCHECK(e == FsError::FS_ERROR_NOT_FOUND, "%s dir end %s", t, en(e));
    FSCHECK(d.read_next(info, nullptr, 0) == FsError::FS_ERROR_INVALID, "%s read_next null name", t);
  }
  FSCHECK(seen_b, "%s b.bin in listing (%d entries)", t, entries);
  uint64_t total = 0, free = 0;
  FSCHECK(fs->space(total, free) == FsError::FS_ERROR_NONE, "%s space", t);
  ESP_LOGI(TAG, "  %s space total=%u free=%u", t, (unsigned) total, (unsigned) free);
  FSCHECK(fs->remove("/b.bin") == FsError::FS_ERROR_NONE, "%s remove", t);
  FSCHECK(fs->remove("/b.bin") == FsError::FS_ERROR_NOT_FOUND, "%s remove again: %s", t, en(fs->last_error()));
  ESP_LOGI(TAG, "== basic %s done pass=%u fail=%u", t, (unsigned) g_pass, (unsigned) g_fail);
}

// Every handle opens the same file, so the pool and not the 8-entry FakeFs directory is the limit
static File g_files[34];
static Dir g_dirs[10];
static int open_all_files(Filesystem *fs) {
  int n = 0;
  for (; n < 34; n++) {
    g_files[n] = fs->open("/pool", OPEN_READ);
    if (!g_files[n].is_open())
      break;
  }
  return n;
}
static int open_all_dirs(Filesystem *fs) {
  int m = 0;
  for (; m < 10; m++) {
    g_dirs[m] = fs->open_dir("/");
    if (!g_dirs[m].is_open())
      break;
  }
  return m;
}

void pools(FakeFs *fs, const char *t, int want_files, int want_dirs) {
  const int pf = fs->pool_files(), pd = fs->pool_dirs();
  ESP_LOGI(TAG, "== pools %s: built with files=%d dirs=%d (want %d/%d)", t, pf, pd, want_files, want_dirs);
  FSCHECK(pf == want_files && pd == want_dirs, "%s pool sizes %d/%d", t, pf, pd);
  {
    File c = fs->open("/pool", OPEN_WRITE | OPEN_CREATE);
  }
  const int n = open_all_files(fs);
  ESP_LOGI(TAG, "  %s opened %d files, then: %s", t, n, en(fs->last_error()));
  FSCHECK(n == want_files && fs->last_error() == FsError::FS_ERROR_TOO_MANY_OPEN, "%s file pool %d %s", t, n,
          en(fs->last_error()));
  if (n > 1) {
    g_files[1].close();
    g_files[1] = fs->open("/pool", OPEN_READ);
    FSCHECK(g_files[1].is_open(), "%s freed file slot reused: %s", t, en(fs->last_error()));
    File extra = fs->open("/pool", OPEN_READ);
    FSCHECK(!extra.is_open() && fs->last_error() == FsError::FS_ERROR_TOO_MANY_OPEN, "%s full again", t);
  }
  for (auto &f : g_files)
    f.close();
  const int m = open_all_dirs(fs);
  ESP_LOGI(TAG, "  %s opened %d dirs, then: %s", t, m, en(fs->last_error()));
  FSCHECK(m == want_dirs && fs->last_error() == FsError::FS_ERROR_TOO_MANY_OPEN, "%s dir pool %d", t, m);
  if (m > 0) {
    g_dirs[0].close();
    g_dirs[0] = fs->open_dir("/");
    FSCHECK(g_dirs[0].is_open(), "%s freed dir slot reused", t);
  }
  for (auto &d : g_dirs)
    d.close();
}

void media(FakeFs *fs, SwapDisk *disk, const char *t) {
  ESP_LOGI(TAG, "== media %s gen=%u", t, (unsigned) disk->get_media_generation());
  {
    File keep = fs->open("/keep.txt", OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE);
    keep.write("persist", 7);
  }
  File f = fs->open("/m.txt", OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE);
  Dir d = fs->open_dir("/");
  FSCHECK(f.is_open() && d.is_open() && f.write("abc", 3) == 3, "%s open before eject", t);
  const uint16_t mounts0 = fs->mount_count();
  disk->eject();
  FSCHECK(!f.is_open() && !d.is_open() && !fs->is_mounted(), "%s handles closed on eject", t);
  FSCHECK(f.write("x", 1) == static_cast<int32_t>(FsError::FS_ERROR_CLOSED), "%s write after eject", t);
  FSCHECK(f.size() == static_cast<int32_t>(FsError::FS_ERROR_CLOSED), "%s size after eject", t);
  FileInfo info;
  FSCHECK(d.read_next(info, reinterpret_cast<char *>(g_rd), 16) == FsError::FS_ERROR_CLOSED, "%s read_next after eject",
          t);
  File g = fs->open("/m.txt", OPEN_READ);
  FSCHECK(!g.is_open() && fs->last_error() == FsError::FS_ERROR_NO_MEDIA, "%s open without media: %s", t,
          en(fs->last_error()));
  disk->insert(false);
  FSCHECK(!f.is_open(), "%s old handle still closed after insert", t);
  File h = fs->open("/keep.txt", OPEN_READ);
  FSCHECK(h.is_open() && fs->is_mounted() && fs->mount_count() == mounts0 + 1, "%s remount on next call: %s mounts %u",
          t, en(fs->last_error()), (unsigned) fs->mount_count());
  int32_t r = h.read(g_rd, 16);
  FSCHECK(r == 7 && memcmp(g_rd, "persist", 7) == 0, "%s closed file survives eject/insert %d", t, (int) r);
  FSCHECK(f.write("y", 1) == static_cast<int32_t>(FsError::FS_ERROR_CLOSED), "%s stale write on new mount", t);
  FSCHECK(f.close() == FsError::FS_ERROR_CLOSED, "%s stale close: %s", t, en(f.close()));
  FSCHECK(d.close() == FsError::FS_ERROR_CLOSED, "%s stale dir close", t);
  h.close();
  // The unmount released the stale handles' slots: both pools fill up again
  const int nf = open_all_files(fs), nd = open_all_dirs(fs);
  FSCHECK(nf == fs->pool_files() && nd == fs->pool_dirs(), "%s slots free after media change: files %d dirs %d", t, nf,
          nd);
  for (auto &x : g_files)
    x.close();
  for (auto &x : g_dirs)
    x.close();
  fs->remove("/pool");
  ESP_LOGI(TAG, "== media %s done gen=%u pass=%u fail=%u", t, (unsigned) disk->get_media_generation(),
           (unsigned) g_pass, (unsigned) g_fail);
}

// 128 eject/insert cycles with no filesystem call in between: 256 generation steps. With an 8-bit generation the
// old handle would look valid again.
void wrap(Filesystem *fs, SwapDisk *disk, const char *t) {
  File f = fs->open("/w.txt", OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE);
  FSCHECK(f.is_open() && f.sync() == FsError::FS_ERROR_NONE, "%s wrap setup", t);
  const uint16_t g0 = disk->get_media_generation();
  for (int i = 0; i < 128; i++) {
    disk->eject();
    disk->insert(false);
  }
  const uint16_t g1 = disk->get_media_generation();
  const bool open = f.is_open();
  const int32_t w = f.write("z", 1);
  ESP_LOGI(TAG, "== wrap %s gen %u -> %u (delta %u) old handle is_open=%d write=%d (%s)", t, (unsigned) g0,
           (unsigned) g1, (unsigned) (uint16_t) (g1 - g0), open, (int) w, en32(w));
  FSCHECK(!open && w == static_cast<int32_t>(FsError::FS_ERROR_CLOSED), "%s handle survived 128 media changes", t);
  FSCHECK(static_cast<uint16_t>(g1 - g0) == 256, "%s generation moved by %u, not 256", t, (unsigned) (g1 - g0));
  File h = fs->open("/w.txt", OPEN_READ);
  FSCHECK(h.is_open(), "%s remount after wrap: %s", t, en(fs->last_error()));
}

void cycles(FakeFs *fs, SwapDisk *disk, const char *t, int n) {
  fs->remove("/cyc.txt");
  const uint16_t m0 = fs->mount_count();
  int ok = 0;
  for (int i = 0; i < n; i++) {
    disk->eject();
    disk->insert(false);
    File f = fs->open("/cyc.txt", OPEN_WRITE | OPEN_CREATE | OPEN_APPEND);
    if (f.is_open() && f.write("c", 1) == 1 && f.close() == FsError::FS_ERROR_NONE)
      ok++;
    if ((i & 63) == 0)
      App.feed_wdt();
  }
  FileInfo info{};
  fs->stat("/cyc.txt", info);
  ESP_LOGI(TAG, "== cycles %s: %d/%d ok, size=%u, gen=%u, mounts %u -> %u", t, ok, n, (unsigned) info.size,
           (unsigned) disk->get_media_generation(), (unsigned) m0, (unsigned) fs->mount_count());
  FSCHECK(ok == n && info.size == static_cast<uint32_t>(n) && fs->mount_count() == static_cast<uint16_t>(m0 + n),
          "%s cycles", t);
}

void mount_fail(Filesystem *fs, SwapDisk *disk, const char *t) {
  ESP_LOGI(TAG, "== mount_fail %s", t);
  fs->set_format_if_mount_failed(false);
  disk->eject();
  disk->insert(true);  // blank media
  File f = fs->open("/x", OPEN_READ);
  FSCHECK(!f.is_open() && fs->last_error() == FsError::FS_ERROR_NO_FILESYSTEM, "%s blank: %s", t, en(fs->last_error()));
  uint32_t reads = disk->reads;
  for (int i = 0; i < 5; i++) {
    File g = fs->open("/x", OPEN_READ);
    FSCHECK(fs->last_error() == FsError::FS_ERROR_NO_FILESYSTEM, "%s repeat %s", t, en(fs->last_error()));
  }
  FileInfo info;
  FSCHECK(fs->stat("/x", info) == FsError::FS_ERROR_NO_FILESYSTEM, "%s stat repeat", t);
  ESP_LOGI(TAG, "  %s reads during 6 repeated calls: %u", t, (unsigned) (disk->reads - reads));
  FSCHECK(disk->reads == reads, "%s retried mount on same media (%u reads)", t, (unsigned) (disk->reads - reads));
  FsError e = fs->mount();
  ESP_LOGI(TAG, "  %s mount(): %s, reads +%u", t, en(e), (unsigned) (disk->reads - reads));
  FSCHECK(e == FsError::FS_ERROR_NO_FILESYSTEM && disk->reads > reads, "%s mount() retries", t);
  e = fs->format();
  File h = fs->open("/x", OPEN_WRITE | OPEN_CREATE);
  FSCHECK(e == FsError::FS_ERROR_NONE && h.is_open(), "%s format then open: %s / %s", t, en(e), en(fs->last_error()));
  h.close();
  // format_if_mount_failed on new blank media
  fs->set_format_if_mount_failed(true);
  disk->eject();
  disk->insert(true);
  File k = fs->open("/y", OPEN_WRITE | OPEN_CREATE);
  FSCHECK(k.is_open(), "%s format_if_mount_failed: %s", t, en(fs->last_error()));
  k.close();
  // New blank media after a failure on other media is tried (no stale "failed" state carried over)
  fs->set_format_if_mount_failed(false);
  disk->eject();
  disk->insert(true);
  reads = disk->reads;
  File z = fs->open("/y", OPEN_READ);
  FSCHECK(fs->last_error() == FsError::FS_ERROR_NO_FILESYSTEM && disk->reads > reads, "%s new media tried: %s", t,
          en(fs->last_error()));
  disk->eject();
  disk->insert(true);
  reads = disk->reads;
  File z2 = fs->open("/y", OPEN_READ);
  FSCHECK(fs->last_error() == FsError::FS_ERROR_NO_FILESYSTEM && disk->reads > reads, "%s second new media tried", t);
  FSCHECK(fs->format() == FsError::FS_ERROR_NONE, "%s format after second blank", t);
  fs->set_format_if_mount_failed(true);
  ESP_LOGI(TAG, "== mount_fail %s done pass=%u fail=%u", t, (unsigned) g_pass, (unsigned) g_fail);
}

void heap(Filesystem *fs, const char *t, int n) {
#ifdef USE_ESP32
  g_fst_task = xTaskGetCurrentTaskHandle();
#endif
  {
    File warm = fs->open("/h.txt", OPEN_WRITE | OPEN_CREATE);
    warm.write("h", 1);
    Dir d = fs->open_dir("/");
  }
  const uint32_t a0 = fst_allocs(), h0 = fst_free();
  int files_ok = 0, dirs_ok = 0;
  for (int i = 0; i < n; i++) {
    File f = fs->open("/h.txt", OPEN_READ | OPEN_WRITE);
    if (f.is_open() && f.seek(0) == 0 && f.write("h", 1) == 1 && f.close() == FsError::FS_ERROR_NONE)
      files_ok++;
    Dir d = fs->open_dir("/");
    if (d.is_open() && d.close() == FsError::FS_ERROR_NONE)
      dirs_ok++;
  }
  const uint32_t a1 = fst_allocs(), h1 = fst_free();
  FSCHECK(files_ok == n && dirs_ok == n, "%s cycles completed: files %d dirs %d of %d", t, files_ok, dirs_ok, n);
#ifdef FST_NO_ALLOC_COUNT
  ESP_LOGI(TAG, "== heap %s: no allocation counter on this platform, allocation checks skipped", t);
  return;
#endif
  // Positive control: one malloc must show in the counter
  void *volatile probe = malloc(24);
  const uint32_t a2 = fst_allocs();
  free(probe);
#ifdef USE_ESP32
  g_fst_task = nullptr;
#endif
  ESP_LOGI(TAG, "  %s control: one malloc(24) moved the counter by %d", t, (int) (a2 - a1));
  FSCHECK(a2 != a1, "%s allocation counter did not see a malloc", t);
  ESP_LOGI(TAG, "== heap %s: %d open/write/close + open_dir/close cycles: allocs %u -> %u, free heap %u -> %u", t, n,
           (unsigned) a0, (unsigned) a1, (unsigned) h0, (unsigned) h1);
  FSCHECK(a1 == a0, "%s allocations during cycles: %d", t, (int) (a1 - a0));
}

// Shutdown: a file written without sync, left open, then App.safe_reboot()
static File g_keep;
static FakeFs *g_shut_fake = nullptr;
static void powerdown_check(SwapDisk *disk) {
  if (g_shut_fake != nullptr) {
    const int32_t sz = g_shut_fake->raw_size("/shut.txt");
    ESP_LOGI(TAG, "POWERDOWN fakefs media size of /shut.txt = %d (want 300)", (int) sz);
    FSCHECK(sz == 300, "open file not closed on shutdown: media size %d", (int) sz);
    summary("shutdown");
  }
}
void prep_shutdown(Filesystem *fs, const char *t, FakeFs *fake, SwapDisk *disk) {
  fs->remove("/shut.txt");
  g_keep = fs->open("/shut.txt", OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE);
  fill(9, 300);
  int32_t w = g_keep.write(g_buf, 300);
  FSCHECK(g_keep.is_open() && w == 300, "%s shutdown setup: open %d write %d", t, g_keep.is_open(), (int) w);
  if (fake != nullptr) {
    g_shut_fake = fake;
    disk->powerdown_cb = powerdown_check;
    const int32_t sz = fake->raw_size("/shut.txt");
    ESP_LOGI(TAG, "PRE-SHUTDOWN %s wrote %d unsynced, media size of /shut.txt = %d", t, (int) w, (int) sz);
    // Otherwise the size 300 after shutdown would not show that the close ran
    FSCHECK(sz != 300, "%s unsynced write already on the media before shutdown", t);
  } else {
    ESP_LOGI(TAG, "PRE-SHUTDOWN %s wrote %d unsynced", t, (int) w);
  }
}

}  // namespace fstest
