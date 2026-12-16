#include "logger.h"
#include <cinttypes>
#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

#if defined(USE_ESP32) && defined(USE_NETWORK)
#include <sdkconfig.h>
#if defined(CONFIG_LWIP_TCPIP_CORE_LOCKING) && defined(USE_ESPHOME_TASK_LOG_BUFFER)
#include "lwip/sys.h"
#define USE_LOGGER_DEFER_UNDER_LWIP_LOCK
#endif
#endif

namespace esphome::logger {

ESPHOME_LOG_TAG(TAG, "logger");

#if (defined(USE_ESP32) || defined(USE_LIBRETINY)) && defined(USE_ESPHOME_TASK_LOG_BUFFER)
// write_header() reads the stored name with this bound; a larger one makes GCC warn about reading past it
static_assert(sizeof(TaskLogMessage::thread_name) == MAX_THREAD_NAME_LENGTH);
#endif

#ifdef USE_LOGGER_DEFER_UNDER_LWIP_LOCK
// lwIP code run under the core lock (tcpip_api_call, netif callbacks) can log. A listener that writes to a socket would
// take that lock again and deadlock, so such a line is queued for loop() instead. It can print after later inline
// lines; on_powerdown() prints what is still queued at a restart.
static inline bool HOT ESPHOME_ALWAYS_INLINE under_lwip_core_lock() {
  return sys_thread_tcpip(LWIP_CORE_LOCK_QUERY_HOLDER) && sys_thread_tcpip(LWIP_CORE_IS_TCPIP_INITIALIZED);
}
#endif

#if defined(USE_ESP32) || defined(USE_HOST) || defined(USE_LIBRETINY) || defined(USE_ZEPHYR)
// Implementation for multi-threaded platforms (ESP32 with FreeRTOS, Host with pthreads, LibreTiny with FreeRTOS,
// Zephyr) Main thread/task always uses direct buffer access for console output and callbacks
//
// For non-main threads/tasks:
//  - WITH task log buffer: Prefer sending to ring buffer for async processing
//    - Avoids allocating stack memory for console output in normal operation
//    - Prevents console corruption from concurrent writes by multiple threads
//    - Messages are serialized through main loop for proper console output
//    - Fallback to emergency console logging only if ring buffer is full
//  - WITHOUT task log buffer: Only emergency console output, no callbacks
//
// Optimized for the common case: 99.9% of logs come from the main thread
void HOT Logger::log_vprintf_(uint8_t level, const char *tag, int line, const char *format, va_list args) {  // NOLINT
  if (level > this->level_for(tag))
    return;

#if defined(USE_ESP32) || defined(USE_LIBRETINY)
  // Get task handle once - used for both main task check and passing to non-main thread handler
  TaskHandle_t current_task = xTaskGetCurrentTaskHandle();
  const bool is_main_task = (current_task == this->main_task_);
#elif defined(USE_ZEPHYR)
  k_tid_t current_task = k_current_get();
  const bool is_main_task = (current_task == this->main_task_);
#else  // USE_HOST
  const bool is_main_task = pthread_equal(pthread_self(), this->main_thread_);
#endif

  // Fast path: main thread, no recursion (99.9% of all logs)
  // Pass nullptr for thread_name since we already know this is the main task
  if (is_main_task && !this->main_task_recursion_guard_) [[likely]] {
#ifdef USE_LOGGER_DEFER_UNDER_LWIP_LOCK
    if (under_lwip_core_lock()) [[unlikely]] {
      this->log_vprintf_non_main_thread_(level, tag, line, format, args, nullptr);
      return;
    }
#endif
    this->log_message_to_buffer_and_send_(this->main_task_recursion_guard_, level, tag, line, format, args, nullptr);
    return;
  }

  // Main task with recursion - silently drop to prevent infinite loop
  if (is_main_task) {
    return;
  }

  // Non-main thread handling (~0.1% of logs)
  // Resolve thread name once and pass it through the logging chain.
  // ESP32/LibreTiny: use TaskHandle_t overload to avoid redundant xTaskGetCurrentTaskHandle()
  // (we already have the handle from the main task check above).
  // Host: pass a stack buffer for pthread_getname_np to write into.
#if defined(USE_ESP32) || defined(USE_LIBRETINY)
  const char *thread_name = this->get_thread_name_(current_task);
#elif defined(USE_ZEPHYR)
  char thread_name_buf[MAX_POINTER_REPRESENTATION];
  const char *thread_name = this->get_thread_name_(thread_name_buf, current_task);
#else  // USE_HOST
  char thread_name_buf[THREAD_NAME_BUF_SIZE];
  const char *thread_name = this->get_thread_name_(thread_name_buf);
#endif
  this->log_vprintf_non_main_thread_(level, tag, line, format, args, thread_name);
}

// Handles non-main thread logging only
// Kept separate from hot path to improve instruction cache performance
void Logger::log_vprintf_non_main_thread_(uint8_t level, const char *tag, int line, const char *format, va_list args,
                                          const char *thread_name) {
  // Check if already in recursion for this non-main thread/task
  if (this->is_non_main_task_recursive_()) {
    return;
  }

  // RAII guard - automatically resets on any return path
  auto guard = this->make_non_main_task_guard_();

  bool message_sent = false;
#ifdef USE_ESPHOME_TASK_LOG_BUFFER
  // For non-main threads/tasks, queue the message for callbacks
  message_sent =
      this->log_buffer_.send_message_thread_safe(level, tag, static_cast<uint16_t>(line), thread_name, format, args);
  if (message_sent) {
    // Enable logger loop to process the buffered message
    // This is safe to call from any context including ISRs
    this->enable_loop_soon_any_context();
  }
#endif
  // Emergency console logging for non-main threads when ring buffer is full or disabled
  // This is a fallback mechanism to ensure critical log messages are visible
  // Note: This may cause interleaved/corrupted console output if multiple threads
  // log simultaneously, but it's better than losing important messages entirely
#ifdef USE_HOST
  if (!message_sent)
#else
  if (!message_sent && this->baud_rate_ > 0)  // If logging is enabled, write to console
#endif
  {
#ifdef USE_HOST
    // Host always has console output - no baud_rate check needed
    static constexpr size_t MAX_CONSOLE_LOG_MSG_SIZE = 512;
#else
    // Maximum size for console log messages (includes null terminator)
    static constexpr size_t MAX_CONSOLE_LOG_MSG_SIZE = 144;
#endif
    char console_buffer[MAX_CONSOLE_LOG_MSG_SIZE];  // MUST be stack allocated for thread safety
    LogBuffer buf{console_buffer, MAX_CONSOLE_LOG_MSG_SIZE};
    this->format_log_to_buffer_with_terminator_(level, tag, line, format, args, buf, thread_name);
    this->write_to_console_(buf);
  }

  // RAII guard automatically resets on return
}
#else
// Implementation for single-task platforms (ESP8266, RP2040)
// Logging calls are NOT thread-safe: the recursion guard is a plain bool and tx_buffer_ has no locking.
void HOT Logger::log_vprintf_(uint8_t level, const char *tag, int line, const char *format, va_list args) {  // NOLINT
  if (level > this->level_for(tag) || this->main_task_recursion_guard_)
    return;
  this->log_message_to_buffer_and_send_(this->main_task_recursion_guard_, level, tag, line, format, args, nullptr);
}
#endif  // USE_ESP32 || USE_HOST || USE_LIBRETINY || USE_ZEPHYR

#ifdef USE_ESP8266
// ESP8266 keeps log format strings in flash.
//
// This function handles format strings stored in flash memory (PROGMEM) to save RAM.
// Uses vsnprintf_P to read the format string directly from flash without copying to RAM.
//
void Logger::log_vprintf_(uint8_t level, const char *tag, int line, const __FlashStringHelper *format,
                          va_list args) {  // NOLINT
  if (level > this->level_for(tag) || this->main_task_recursion_guard_)
    return;

  this->log_message_to_buffer_and_send_(this->main_task_recursion_guard_, level, tag, line, format, args, nullptr);
}
#endif  // USE_ESP8266

// Not shared with log_message_to_buffer_and_send_(): sharing it slows formatted lines
inline void HOT ESPHOME_ALWAYS_INLINE Logger::send_unformatted_line_(uint8_t level, const char *tag, LogBuffer &buf) {
#ifdef USE_LOGGER_BOOT_LOG_BUFFER
  if (!this->boot_log_done_)
    this->boot_log_capture_(level, tag, buf);
#endif
  this->notify_listeners_(level, tag, buf);
  this->write_log_buffer_to_console_(buf);
}

bool HOT Logger::log_str_(uint8_t level, const char *tag, int line, const char *msg) {
  if (level > this->level_for(tag))
    return true;
  // Check the task first: the guard belongs to the main task and must not be read from other threads
  if (!this->is_main_task_())
    return false;
  if (this->main_task_recursion_guard_)
    return true;
#ifdef USE_LOGGER_DEFER_UNDER_LWIP_LOCK
  // The formatting path queues it
  if (under_lwip_core_lock()) [[unlikely]]
    return false;
#endif
  RecursionGuard guard(this->main_task_recursion_guard_);
  LogBuffer buf{this->tx_buffer_, ESPHOME_LOGGER_TX_BUFFER_SIZE};
  buf.write_header(level, tag, line, nullptr);
  buf.write_unformatted_body(msg, strlen(msg));
  this->send_unformatted_line_(level, tag, buf);
  return true;
}

#ifdef USE_ESP8266
void Logger::log_str_(uint8_t level, const char *tag, int line, const __FlashStringHelper *msg) {
  if (level > this->level_for(tag) || this->main_task_recursion_guard_)
    return;
  RecursionGuard guard(this->main_task_recursion_guard_);
  LogBuffer buf{this->tx_buffer_, ESPHOME_LOGGER_TX_BUFFER_SIZE};
  buf.write_header(level, tag, line, nullptr);
  buf.write_unformatted_body_p(reinterpret_cast<PGM_P>(msg));
  this->send_unformatted_line_(level, tag, buf);
}
#endif  // USE_ESP8266

#if defined(USE_LOGGER_RUNTIME_TAG_LEVELS) || defined(USE_LOGGER_BOOT_LOG_PER_TAG_LEVELS)
// Level for tag from a per-tag map, or fallback when the tag has none; tags may live in flash
static inline uint8_t tag_level(const std::map<const char *, uint8_t, CStrCompare> &levels, const char *tag,
                                uint8_t fallback) {
  if (levels.empty())
    return fallback;
  auto it = levels.find(FlashTag{tag});
  return it != levels.end() ? it->second : fallback;
}
#endif

uint8_t Logger::get_log_level(const char *tag) { return this->level_for(tag); }

inline uint8_t Logger::level_for(const char *tag) {
#ifdef USE_LOGGER_RUNTIME_TAG_LEVELS
  return tag_level(this->log_levels_, tag, this->current_level_);
#else
  return this->current_level_;
#endif
}

#ifdef USE_LOGGER_BOOT_LOG_BUFFER
inline uint8_t Logger::boot_level_for_(const char *tag) {
#ifdef USE_LOGGER_BOOT_LOG_PER_TAG_LEVELS
  return tag_level(this->boot_log_levels_, tag, ESPHOME_LOGGER_BOOT_LOG_LEVEL);
#else
  return ESPHOME_LOGGER_BOOT_LOG_LEVEL;
#endif
}
#endif

Logger::Logger(uint32_t baud_rate) : baud_rate_(baud_rate) {
#if defined(USE_ESP32) || defined(USE_LIBRETINY)
  this->main_task_ = xTaskGetCurrentTaskHandle();
#elif defined(USE_ZEPHYR)
  this->main_task_ = k_current_get();
#elif defined(USE_HOST)
  this->main_thread_ = pthread_self();
#endif
}

#if defined(USE_ESPHOME_TASK_LOG_BUFFER) || defined(USE_LOGGER_ZEPHYR_CDC_LOOP)
void Logger::loop() {
  this->process_messages_();
#ifdef USE_LOGGER_ZEPHYR_CDC_LOOP
  this->cdc_loop_();
#endif
}
#endif

#if defined(USE_ESPHOME_TASK_LOG_BUFFER) || defined(USE_LOGGER_WAIT_TX_DONE)
void Logger::on_powerdown() {
  // The loop no longer runs, so print what other tasks logged; not when a log listener itself restarted
  if (!this->main_task_recursion_guard_)
    this->process_messages_(UINT16_MAX);
#ifdef USE_LOGGER_WAIT_TX_DONE
  this->wait_tx_done_();
#endif
}
#endif

void Logger::process_messages_(uint16_t max_messages) {
#ifdef USE_ESPHOME_TASK_LOG_BUFFER
  // Process any buffered messages when available
  if (this->log_buffer_.has_messages()) {
    // Prevent main-task logs emitted by listener callbacks (e.g. the API send path) from re-entering
    // and corrupting the shared tx_buffer_ / API shared_write_buffer_ while we are draining here.
    // Mirrors the guard held by log_message_to_buffer_and_send_ on the synchronous logging path.
    RecursionGuard guard(this->main_task_recursion_guard_);
    logger::TaskLogBuffer::LogMessage *message;
    uint16_t text_length;
    for (; max_messages != 0 && this->log_buffer_.borrow_message_main_loop(message, text_length); --max_messages) {
      const char *thread_name = message->thread_name[0] != '\0' ? message->thread_name : nullptr;
      LogBuffer buf{this->tx_buffer_, ESPHOME_LOGGER_TX_BUFFER_SIZE};
      this->format_buffered_message_and_notify_(message->level, message->tag, message->line, thread_name,
                                                message->text_data(), text_length, buf);
      // Release the message to allow other tasks to use it as soon as possible
      this->log_buffer_.release_message_main_loop();
      this->write_log_buffer_to_console_(buf);
    }
    // Stopped by the cap: run the next pass now, not after loop_interval. A failed borrow (a writer
    // holds the LibreTiny mutex) waits for the next pass so the writer can run
    if (max_messages == 0 && this->log_buffer_.has_messages())
      App.wake_loop_threadsafe();
  }
  // Zephyr with USB CDC keeps the loop running for cdc_loop_()
#ifndef USE_LOGGER_ZEPHYR_CDC_LOOP
  else {
    // A concurrent enable_loop_soon_any_context() still wakes the next iteration
    this->disable_loop();
  }
#endif
#endif  // USE_ESPHOME_TASK_LOG_BUFFER
}

#ifdef USE_LOGGER_BOOT_LOG_BUFFER
// Each boot_log_buffer_ record is this header followed by len bytes of text
struct __attribute__((packed)) BootLogRecord {
  uint16_t len;
  uint8_t level;
  uint32_t ms;
  const char *tag;  // tags are string literals, so the pointer stays valid
};
// Stored text is capped so the replay header, the reset and the null terminator always fit in the transmit buffer
static constexpr uint16_t BOOT_LOG_MAX_TEXT =
    ESPHOME_LOGGER_TX_BUFFER_SIZE - LogBuffer::REPLAY_HEADER_MAX_SIZE - LogBuffer::ANSI_RESET_LEN - 1;

void Logger::boot_log_capture_(uint8_t level, const char *tag, const LogBuffer &buf) {
  // The most verbose level any tag keeps; cheaper than the per-tag lookup for the lines that cannot qualify
  if (level > ESPHOME_LOGGER_BOOT_LOG_MAX_LEVEL || level == ESPHOME_LOG_LEVEL_NONE ||
      level > this->boot_level_for_(tag))
    return;
  // Strip the color write_header put in front and the reset at the end; the replay adds its own around the stamp
  const char *text = buf.data;
  uint16_t len = buf.pos;
  if (len >= LogBuffer::ANSI_COLOR_LEN && text[0] == '\033') {
    text += LogBuffer::ANSI_COLOR_LEN;
    len -= LogBuffer::ANSI_COLOR_LEN;
  }
  if (len >= LogBuffer::ANSI_RESET_LEN &&
      memcmp(text + len - LogBuffer::ANSI_RESET_LEN, "\033[0m", LogBuffer::ANSI_RESET_LEN) == 0)
    len -= LogBuffer::ANSI_RESET_LEN;
  if (len > BOOT_LOG_MAX_TEXT)
    len = BOOT_LOG_MAX_TEXT;
  if (this->boot_log_pos_ + sizeof(BootLogRecord) + len > ESPHOME_LOGGER_BOOT_LOG_BUFFER_SIZE) {
    this->boot_log_dropped_++;
    return;
  }
  const BootLogRecord record{len, level, millis(), tag};
  char *p = this->boot_log_buffer_ + this->boot_log_pos_;
  memcpy(p, &record, sizeof(record));
  memcpy(p + sizeof(record), text, len);
  this->boot_log_pos_ += sizeof(record) + len;
}

void Logger::replay_boot_logs() {
  // The replay shares tx_buffer_ with normal logging, so it is dropped like any other re-entrant log
  bool &recursion_guard = this->main_task_recursion_guard_;
  if (recursion_guard)
    return;
  this->boot_log_done_ = true;  // Stops capture first, so the replay output is not buffered again
  // Dropped lines are reported at WARN so a device at level WARN still learns the buffer was too small
  esp_log_printf_(this->boot_log_dropped_ > 0 ? ESPHOME_LOG_LEVEL_WARN : ESPHOME_LOG_LEVEL_INFO, TAG, __LINE__,
                  ESPHOME_LOG_FORMAT("Replaying boot logs (%u bytes used, %u lines dropped)"), this->boot_log_pos_,
                  this->boot_log_dropped_);
  RecursionGuard guard(recursion_guard);
  uint16_t pos = 0;
  while (pos + sizeof(BootLogRecord) <= this->boot_log_pos_) {
    BootLogRecord record;
    memcpy(&record, this->boot_log_buffer_ + pos, sizeof(record));
    const char *text = this->boot_log_buffer_ + pos + sizeof(record);
    pos += sizeof(record) + record.len;
    if (record.level > this->level_for(record.tag))
      continue;
    // The stored text already carries its [LEVEL][tag:line] header
    LogBuffer buf{this->tx_buffer_, ESPHOME_LOGGER_TX_BUFFER_SIZE};
    buf.write_replay_header(record.level, record.ms);
    buf.write_body(text, record.len);
    this->notify_listeners_(record.level, record.tag, buf);
    this->write_log_buffer_to_console_(buf);
  }
}
#else
void Logger::replay_boot_logs() { ESP_LOGW(TAG, "Boot log buffer not configured (set 'boot_log_buffer_size')"); }
#endif  // USE_LOGGER_BOOT_LOG_BUFFER
#ifdef USE_LOGGER_RUNTIME_TAG_LEVELS
void Logger::set_log_level(const char *tag, uint8_t log_level) { this->log_levels_[tag] = log_level; }
#endif
#ifdef USE_LOGGER_BOOT_LOG_PER_TAG_LEVELS
void Logger::set_boot_log_level(const char *tag, uint8_t log_level) { this->boot_log_levels_[tag] = log_level; }
#endif

// Log level strings - packed into flash on ESP8266, indexed by log level (0-7)
PROGMEM_STRING_TABLE(LogLevelStrings, "NONE", "ERROR", "WARN", "INFO", "CONFIG", "DEBUG", "VERBOSE", "VERY_VERBOSE");

#ifndef USE_HOST
const LogString *Logger::get_uart_selection_() {
#ifdef USE_LOGGER_UART_SELECTION_DEFAULT
  // LibreTiny resolves DEFAULT to the board's port only when serial logging is on
  if (this->baud_rate_ > 0) {
    switch (this->get_uart()) {
      case UART_SELECTION_UART0:
        return LOG_STR("UART0");
      case UART_SELECTION_UART1:
        return LOG_STR("UART1");
      default:
        return LOG_STR("UART2");
    }
  }
#endif
  return LOG_STR(ESPHOME_LOGGER_UART_NAME);
}
#endif

void Logger::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Logger:\n"
                "  Max Level: %s\n"
                "  Initial Level: %s",
                LOG_STR_ARG(LogLevelStrings::get_log_str(ESPHOME_LOG_LEVEL)),
                LOG_STR_ARG(LogLevelStrings::get_log_str(this->current_level_)));
#ifndef USE_HOST
  ESP_LOGCONFIG(TAG,
                "  Log Baud Rate: %" PRIu32 "\n"
                "  Hardware UART: %s",
                this->baud_rate_, LOG_STR_ARG(get_uart_selection_()));
#endif
#ifdef USE_ESPHOME_TASK_LOG_BUFFER
#ifdef USE_HOST
  ESP_LOGCONFIG(TAG, "  Task Log Buffer Slots: %u", static_cast<unsigned int>(this->log_buffer_.size()));
#else
  ESP_LOGCONFIG(TAG, "  Task Log Buffer Size: %u bytes", static_cast<unsigned int>(this->log_buffer_.size()));
#endif
#endif
#ifdef USE_LOGGER_BOOT_LOG_BUFFER
  ESP_LOGCONFIG(TAG, "  Boot Log Buffer Size: %u bytes", ESPHOME_LOGGER_BOOT_LOG_BUFFER_SIZE);
#endif

#ifdef USE_LOGGER_RUNTIME_TAG_LEVELS
  for (auto &it : this->log_levels_) {
    ESP_LOGCONFIG(TAG, "  Level for '%s': %s", it.first, LOG_STR_ARG(LogLevelStrings::get_log_str(it.second)));
  }
#endif
#ifdef USE_LOGGER_BOOT_LOG_PER_TAG_LEVELS
  for (auto &it : this->boot_log_levels_) {
    ESP_LOGCONFIG(TAG, "  Boot Level for '%s': %s", it.first, LOG_STR_ARG(LogLevelStrings::get_log_str(it.second)));
  }
#endif
#ifdef USE_ZEPHYR
  this->dump_crash_();
#ifdef USE_BOOTLOADER_ADAFRUIT
  this->dump_bootloader_();
#endif
  if (!device_is_ready(this->uart_dev_)) {
    ESP_LOGE(TAG, "  %s is not ready.", LOG_STR_ARG(get_uart_selection_()));
  }
#endif
  // Warn users that VERBOSE/VERY_VERBOSE logging impacts performance.
  // Only the compiled log level matters — all log calls up to this level
  // are in the binary and will be formatted (vsnprintf) and block UART.
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERY_VERBOSE
  ESP_LOGW(TAG, "VERY_VERBOSE logging is active — significant performance impact, short-term debugging only\n"
                "  May cause connection instability. Set log level to DEBUG or lower for long-term use.");
#elif ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  ESP_LOGI(TAG, "VERBOSE logging is active — performance impact, short-term debugging only\n"
                "  Set log level to DEBUG or lower for long-term use.");
#endif
}

void Logger::set_log_level(uint8_t level) {
  if (level > ESPHOME_LOG_LEVEL) {
    level = ESPHOME_LOG_LEVEL;
    ESP_LOGW(TAG, "Cannot set log level higher than pre-compiled %s",
             LOG_STR_ARG(LogLevelStrings::get_log_str(ESPHOME_LOG_LEVEL)));
  }
  this->current_level_ = level;
#ifdef USE_LOGGER_LEVEL_LISTENERS
  for (auto *listener : this->level_listeners_)
    listener->on_log_level_change(level);
#endif
}

Logger *global_logger = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

}  // namespace esphome::logger
