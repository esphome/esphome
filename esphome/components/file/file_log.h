#pragma once

#include "esphome/core/defines.h"
#ifdef USE_FILE_LOG

#include <cstddef>
#include <cstdint>

#include "esphome/components/filesystem/filesystem.h"
#include "esphome/core/component.h"
#include "file_ref.h"

#ifdef USE_TIME
#include "esphome/components/time/real_time_clock.h"
#endif

namespace esphome::file {

/** Writes every log line at or below a level to a file, each with a timestamp.
 *
 * Lines are collected in RAM and written, then synced, on the component's own interval, so the cost of the write
 * is not charged to the code that logged. A full buffer is written at once. ANSI color codes are left out, and
 * text marked secret is replaced by "[redacted]".
 */
class FileLog final : public Component {
 public:
  FileLog(FileRef *file, uint8_t level, uint32_t max_size, uint32_t sync_interval_ms)
      : file_(file), max_size_(max_size), sync_interval_ms_(sync_interval_ms), level_(level) {
    file->set_on_change({this, [](void *self) { static_cast<FileLog *>(self)->release_(); }});
  }
#ifdef USE_TIME
  void set_time(time::RealTimeClock *time) { this->time_ = time; }
#endif

  void setup() override;
  void dump_config() override;
  void on_shutdown() override;

  void on_log(uint8_t level, const char *tag, const char *message, size_t len);
  /// Write the collected lines and sync the file.
  void sync();

  static constexpr size_t BUFFER_SIZE = 512;

 protected:
  bool open_();
  void rotate_();
  void release_();
  size_t write_timestamp_(char *buf, size_t size);
  /// Write the collected lines. They are dropped if the write fails, and the file is opened again for the next one.
  bool write_buffer_();
  /// Close the file. Lines written but not synced are then stored by the filesystem.
  void close_();
  void set_write_warning_();
  /// Returns false once a write of the full buffer failed, so the rest of the line is left out.
  bool append_(const char *data, size_t len);
  /// Append a log message, leaving out its color codes and secrets.
  bool append_message_(const char *message, size_t len);

  FileRef *file_;
#ifdef USE_TIME
  time::RealTimeClock *time_{nullptr};
#endif
  filesystem::File log_;
  uint32_t max_size_;
  uint32_t sync_interval_ms_;
  uint32_t size_{0};
  uint16_t pos_{0};
  uint8_t level_;
  bool unsynced_{false};
  // Lines logged while the buffer is written, by the storage driver for one, are dropped
  bool writing_{false};
  char buf_[BUFFER_SIZE];
};

}  // namespace esphome::file

#endif  // USE_FILE_LOG
