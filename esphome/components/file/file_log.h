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

/** Collects one log line in a small buffer and writes it to a file in pieces.
 *
 * ANSI color codes are left out, and text marked secret is replaced by "[redacted]".
 */
class LogLineWriter {
 public:
  explicit LogLineWriter(filesystem::File &file) : file_(file) {}

  void append(const char *data, size_t len);
  /// Append a log message, leaving out its color codes and secrets.
  void append_message(const char *message, size_t len);
  /// Write what is left in the buffer. Returns the bytes written to the file, or -1 after a write failed.
  int32_t finish();

  static constexpr size_t BUFFER_SIZE = 128;

 protected:
  void flush_();

  filesystem::File &file_;
  int32_t written_{0};
  size_t pos_{0};
  char buf_[BUFFER_SIZE];
};

/// Writes every log line at or below a level to a file, each with a timestamp.
class FileLog final : public Component {
 public:
  FileLog(FileRef *file, uint8_t level, uint32_t max_size) : file_(file), max_size_(max_size), level_(level) {
    // Opened again at the next line
    file->set_on_change({this, [](void *self) { static_cast<FileLog *>(self)->log_.close(); }});
  }
#ifdef USE_TIME
  void set_time(time::RealTimeClock *time) { this->time_ = time; }
#endif

  void setup() override;
  void dump_config() override;
  void on_shutdown() override;

  /// Write one line. The logger calls it on the main loop.
  void on_log(uint8_t level, const char *tag, const char *message, size_t len);
  /// Make sure the lines written so far are stored on the media.
  void sync();

 protected:
  bool open_();
  void rotate_();
  size_t write_timestamp_(char *buf, size_t size);

  FileRef *file_;
#ifdef USE_TIME
  time::RealTimeClock *time_{nullptr};
#endif
  filesystem::File log_;
  uint32_t max_size_;
  uint32_t size_{0};
  uint8_t level_;
  bool unsynced_{false};
};

}  // namespace esphome::file

#endif  // USE_FILE_LOG
