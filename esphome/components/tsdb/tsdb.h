#pragma once

#ifdef USE_ESP_IDF

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/static_task.h"
#include "esphome/core/string_ref.h"
#include "esphome/components/filesystem/filesystem.h"
#include "esphome/components/sensor/sensor.h"
#ifdef USE_TIME
#include "esphome/components/time/real_time_clock.h"
#endif

#include "esp_err.h"
#include "esp_tsdb.h"

#include "tsdb_math.h"

namespace esphome::tsdb {

// A vfs_path is at most 15 bytes and file at most 64, plus the slash, a slot suffix
// ("/.d/h0") and the terminator. The schemas enforce the byte limits.
static constexpr size_t PATH_BUFFER_SIZE = 128;
using PathBuffer = std::array<char, PATH_BUFFER_SIZE>;

// Result of the header inspection done before tsdb_open(), which unlinks a file it
// cannot read before any schema check.
enum class HistoryState : uint8_t {
  HISTORY_STATE_MISSING = 0,
  HISTORY_STATE_READABLE = 1,
  HISTORY_STATE_UNREADABLE = 2,  // content the engine cannot use
  HISTORY_STATE_IO_ERROR = 3,    // may read fine after a restart
};

// What the storage task is asked to do: every one of these can rewrite most of the file.
enum class StorageJob : uint8_t {
  STORAGE_JOB_WRITE = 0,
  STORAGE_JOB_SYNC = 1,
  STORAGE_JOB_CLOSE = 2,
};

// The one flag shared with the storage task: the main loop sets RUNNING, the task sets DONE,
// and the main loop applies the result and returns it to IDLE. The main loop leaves the
// database, the values and the job results alone in every state but IDLE.
enum class StorageState : uint8_t {
  STORAGE_STATE_IDLE = 0,
  STORAGE_STATE_RUNNING = 1,
  STORAGE_STATE_DONE = 2,
};

struct TsdbColumn {
  StringRef name;
  sensor::Sensor *source{nullptr};
  double scale{1.0};
  double offset{0.0};
  int16_t held{tsdbmath::RAW_UNKNOWN};
  bool hold_warned{false};
  bool sentinel_warned{false};
  bool saturated_warned{false};
};

class TsdbComponent final : public PollingComponent {
 public:
  void setup() override;
  void update() override;
  void loop() override;
  void dump_config() override;
  void on_shutdown() override;

  void set_file(const char *file) { this->file_ = StringRef(file); }
  void set_filesystem(filesystem::Filesystem *fs) { this->filesystem_ = fs; }
  void set_recreate_on_schema_change(bool recreate) { this->recreate_on_schema_change_ = recreate; }
  void set_max_file_size(uint32_t bytes) { this->max_file_size_ = bytes; }
  void set_index_stride(uint32_t stride) { this->index_stride_ = stride; }
  void set_buffer_pool_size(uint32_t bytes) { this->buffer_pool_size_ = bytes; }
  void set_memory_mode(tsdbmath::MemoryMode mode) { this->memory_mode_ = mode; }
  void set_paged_allocation(bool paged) { this->paged_allocation_ = paged; }
  void set_page_size(uint32_t bytes) { this->page_size_ = bytes; }
  void set_sync_interval(uint32_t ms) { this->sync_interval_ = ms; }
  void set_min_free_bytes(uint32_t bytes) { this->min_free_bytes_ = bytes; }
  void set_require_time(bool require) { this->require_time_ = require; }
  void set_missing_policy(tsdbmath::MissingPolicy policy) { this->missing_policy_ = policy; }
#ifdef USE_TIME
  void set_time_source(time::RealTimeClock *clock) { this->time_ = clock; }
#endif

  void add_column(const char *name, double scale, double offset);
  void set_column_source(size_t index, sensor::Sensor *source);

 protected:
  bool waiting_for_media_();
  // Checks the filesystem and opens the history, once the media is there.
  void start_();
  bool check_filesystem_();
  bool open_database_();
  HistoryState inspect_history_(const char *path, const LogString **reason) const;
  void log_init_failure_();
  void close_database_();
  // on_task closes on the storage task: closing rewrites the header, too slow for a media that fails.
  void invalidate_database_(const LogString *reason, bool on_task = false);
  // Whether esp_tsdb would refuse to open what is on the flash for its record count.
  bool wrapped_past_reopen_() const;
  void reopen_if_lost_();
  bool read_saved_index_stride_(uint32_t *stride) const;
  bool resolve_timestamp_(uint32_t *timestamp, const LogString *&degraded);
  bool collect_values_(const LogString *&degraded);
  bool write_record_();
  void finish_write_();
  void count_failed_write_();
  void after_write_();
  void flush_(bool force);
  void finish_sync_();
  void start_job_(StorageJob job);
  void run_job_();
  void consume_job_result_();
  bool wait_for_job_();
  bool busy_() const {
    return this->storage_state_.load(std::memory_order_acquire) !=
           static_cast<uint8_t>(StorageState::STORAGE_STATE_IDLE);
  }
  static void storage_task_fn(void *arg);
  bool saved_names_match_() const;
  bool saved_encoding_usable_(uint32_t columns, bool *unreadable) const;
  bool encoding_matches_(bool *unreadable) const;
  bool remove_encoding_();
  bool schema_matches_(bool *unreadable) const;
  PathBuffer format_path_() const;
  bool remove_sidecars_();
  bool sidecar_advanced_();
  // wrapped, when given, reports a slot esp_tsdb would reject for its record count.
  uint32_t newest_sidecar_seq_on_disk_(bool *wrapped = nullptr, bool *unreadable = nullptr) const;
  bool read_disk_header_(tsdb_header_t *header) const;
  bool folded_header_matches_();
  static uint64_t free_space_probe();

  // Sized by TSDB_COLUMN_COUNT, emitted by the Python config; defines.h covers static analysis.
  StaticVector<TsdbColumn, TSDB_COLUMN_COUNT> columns_;
  StaticVector<int16_t, TSDB_COLUMN_COUNT> values_;
  StringRef file_{"history.tsdb"};
  filesystem::Filesystem *filesystem_{nullptr};
#ifdef USE_TIME
  time::RealTimeClock *time_{nullptr};
#endif
  void *db_{nullptr};
  uint32_t max_file_size_{224 * 1024};
  uint32_t index_stride_{tsdbmath::INDEX_DEFAULT_STRIDE};
  uint32_t buffer_pool_size_{4096};
  uint32_t page_size_{4096};
  uint32_t sync_interval_{60000};
  uint32_t min_free_bytes_{32768};
  uint32_t last_reopen_{0};
  uint32_t last_sync_{0};
  uint32_t last_timestamp_{0};
  // Added to an uptime timestamp so the series continues after the newest stored record.
  uint32_t uptime_offset_{0};
  // Newest durable header slot sequence seen, so a failed slot write is noticed.
  uint32_t newest_sidecar_seq_{0};
  StaticTask storage_task_;
  // The record being written, applied by the main loop once the job is done.
  const LogString *pending_degraded_{nullptr};
  uint32_t pending_timestamp_{0};
  // Set by the job, read by the main loop after DONE.
  esp_err_t job_error_{ESP_OK};
  uint32_t writes_{0};
  uint32_t write_errors_{0};
  uint8_t failed_writes_{0};  // in a row
  uint32_t reopen_errors_{0};
  uint32_t dropped_{0};
  uint32_t dropped_missing_{0};
  uint32_t dropped_backwards_{0};
  uint32_t dropped_busy_{0};
  uint32_t uptime_timestamps_{0};
  uint32_t saturated_{0};
  uint32_t held_{0};
  uint32_t sentinel_{0};

  std::atomic<uint8_t> storage_state_{static_cast<uint8_t>(StorageState::STORAGE_STATE_IDLE)};
  StorageJob job_{StorageJob::STORAGE_JOB_WRITE};
  tsdbmath::MemoryMode memory_mode_{tsdbmath::MEMORY_AUTO};
  tsdbmath::MissingPolicy missing_policy_{tsdbmath::MISSING_SKIP};
  bool recreate_on_schema_change_{false};
  bool require_time_{true};
  bool paged_allocation_{false};
  bool db_lost_{false};
  bool dirty_{false};
  bool warned_time_{false};
  // Whether the job's result reached the flash: the engine does not report every failed write.
  bool job_durable_{false};
  bool job_wrapped_{false};  // set by a sync: a reopen would be refused
  bool wrap_warned_{false};
  bool shutting_down_{false};
  // Raised by a failed sync and cleared by the next one, never by a successful write.
  bool sync_failed_{false};
};

}  // namespace esphome::tsdb

#endif  // USE_ESP_IDF
