#pragma once

#include <cstdarg>
#include <map>
#include <span>
#include <type_traits>
#if defined(USE_ESP32) || defined(USE_HOST)
#include <pthread.h>
#endif
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#ifdef ESPHOME_DEBUG_SCHEDULER
#include "esphome/core/scheduler.h"  // SCHEDULER_LOG_TAG, skipped by on_message
#include "esphome/core/time_64.h"    // TIME_64_LOG_TAG
#endif

#include "log_buffer.h"
#include "task_log_buffer_host.h"
#include "task_log_buffer_esp32.h"
#include "task_log_buffer_libretiny.h"
#include "task_log_buffer_zephyr.h"

#ifdef USE_ARDUINO
#if defined(USE_ESP8266)
#include <HardwareSerial.h>
#endif  // USE_ESP8266
#ifdef USE_RP2
#include <HardwareSerial.h>
#include <SerialUSB.h>
#endif  // USE_RP2
#endif  // USE_ARDUINO

#ifdef USE_ESP32
#include <driver/uart.h>
#endif  // USE_ESP32

#ifdef USE_ZEPHYR
#include <zephyr/kernel.h>
struct device;
#endif

// ESP32 UART or USB Serial/JTAG console
#if defined(USE_ESP32) && !defined(USE_LOGGER_UART_SELECTION_USB_CDC)
#define USE_LOGGER_WAIT_TX_DONE
#endif

namespace esphome::logger {

/// Log level names, indexed by log level (0-7); packed into flash on ESP8266
PROGMEM_STRING_TABLE(LogLevelStrings, "NONE", "ERROR", "WARN", "INFO", "CONFIG", "DEBUG", "VERBOSE", "VERY_VERBOSE");

/** Callback for receiving log messages; request a slot with logger.request_log_listener() in to_code.
 *
 * Usage:
 *   // In your component's setup():
 *   if (logger::global_logger != nullptr)
 *     logger::global_logger->add_log_callback(
 *         [this](uint8_t level, const char *tag, const char *message, size_t message_len) {
 *           this->on_log(level, tag, message, message_len);
 *         });
 */
using LogCallback = InstanceCallback<void(uint8_t, const char *, const char *, size_t)>;

#ifdef USE_LOGGER_LEVEL_LISTENERS
/** Interface for receiving log level changes without std::function overhead.
 *
 * Components can implement this interface instead of using lambdas with std::function
 * to reduce flash usage from std::function type erasure machinery.
 *
 * Usage:
 *   class MyComponent : public Component, public LoggerLevelListener {
 *    public:
 *     void setup() override {
 *       if (logger::global_logger != nullptr)
 *         logger::global_logger->add_level_listener(this);
 *     }
 *     void on_log_level_change(uint8_t level) override {
 *       // Handle log level change
 *     }
 *   };
 */
class LoggerLevelListener {
 public:
  virtual void on_log_level_change(uint8_t level) = 0;
};
#endif

// RAM map keys compared with a tag that may be in PROGMEM, without copying it
struct FlashTag {
  const char *tag;
};
struct CStrCompare {
  using is_transparent = void;
  bool operator()(const char *a, const char *b) const { return strcmp(a, b) < 0; }
  bool operator()(const char *key, FlashTag t) const { return ESPHOME_strcmp_P(key, t.tag) < 0; }
  bool operator()(FlashTag t, const char *key) const { return ESPHOME_strcmp_P(key, t.tag) > 0; }
};

// Stack buffer size for retrieving thread/task names from the OS
// macOS allows up to 64 bytes, Linux up to 16
static constexpr size_t THREAD_NAME_BUF_SIZE = 64;

#if defined(USE_ESP32) || defined(USE_ESP8266) || defined(USE_RP2) || defined(USE_LIBRETINY) || defined(USE_ZEPHYR)
/** Enum for logging UART selection
 *
 * Advanced configuration (pin selection, etc) is not supported.
 */
enum UARTSelection : uint8_t {
#ifdef USE_LIBRETINY
  UART_SELECTION_DEFAULT = 0,
  UART_SELECTION_UART0,
#else
  UART_SELECTION_UART0 = 0,
#endif
  UART_SELECTION_UART1,
#if defined(USE_LIBRETINY) || defined(USE_ESP32_VARIANT_ESP32)
  UART_SELECTION_UART2,
#endif
#ifdef USE_LOGGER_USB_CDC
  UART_SELECTION_USB_CDC,
#endif
#ifdef USE_LOGGER_USB_SERIAL_JTAG
  UART_SELECTION_USB_SERIAL_JTAG,
#endif
#ifdef USE_ESP8266
  UART_SELECTION_UART0_SWAP,
#endif  // USE_ESP8266
};

// The port chosen by hardware_uart, fixed at build time
static constexpr UARTSelection CONFIGURED_UART_SELECTION = ESPHOME_LOGGER_UART_SELECTION;
#endif  // USE_ESP32 || USE_ESP8266 || USE_RP2 || USE_LIBRETINY || USE_ZEPHYR

/**
 * @brief Logger component for all ESPHome logging.
 *
 * This class implements a multi-platform logging system with protection against recursion.
 *
 * Recursion Protection Strategy:
 * - On ESP32: Uses task-specific recursion guards
 *   * Main task: Uses a dedicated boolean member variable for efficiency
 *   * Other tasks: Uses pthread TLS with a dynamically allocated key for task-specific state
 * - On single-task platforms: Uses the main task guard alone
 *
 * We use pthread TLS via pthread_key_create to create a unique key for storing
 * task-specific recursion state, which:
 * 1. Efficiently handles multiple tasks without locks or mutexes
 * 2. Works with ESP-IDF's pthread implementation that uses a linked list for TLS variables
 * 3. Avoids the limitations of the fixed FreeRTOS task local storage slots
 */
class Logger final : public Component {
 public:
  explicit Logger(uint32_t baud_rate);
#if defined(USE_ESPHOME_TASK_LOG_BUFFER) || defined(USE_LOGGER_ZEPHYR_CDC_LOOP)
  void loop() override;
#endif
#if defined(USE_RP2_CRASH_HANDLER) && defined(USE_LOGGER_UART_SELECTION_USB_CDC)
  void setup() override;
#endif
#if defined(USE_ESPHOME_TASK_LOG_BUFFER) || defined(USE_LOGGER_WAIT_TX_DONE)
  void on_powerdown() override;
#endif
  /// Manually set the baud rate for serial, set to 0 to disable.
  void set_baud_rate(uint32_t baud_rate) { this->baud_rate_ = baud_rate; }
  uint32_t get_baud_rate() const { return this->baud_rate_; }
#if defined(USE_ARDUINO) && !defined(USE_ESP32)
  Stream *get_hw_serial() const { return this->hw_serial_; }
#endif
#ifdef USE_ESP32
  /// UART_NUM_0 when logging to USB
  constexpr uart_port_t get_uart_num() const {
#if defined(USE_LOGGER_UART_SELECTION_USB_CDC) || defined(USE_LOGGER_UART_SELECTION_USB_SERIAL_JTAG)
    return UART_NUM_0;
#else
    return static_cast<uart_port_t>(CONFIGURED_UART_SELECTION);
#endif
  }
#endif
#if defined(USE_ESP32) || defined(USE_HOST)
  void create_pthread_key() { pthread_key_create(&this->log_recursion_key_, nullptr); }
#endif
#if defined(USE_ESP32) || defined(USE_ESP8266) || defined(USE_RP2) || defined(USE_LIBRETINY) || defined(USE_ZEPHYR)
  /// Get the UART used by the logger.
#ifdef USE_LIBRETINY
  // DEFAULT resolves to the board's default port
  constexpr UARTSelection get_uart() const {
    return CONFIGURED_UART_SELECTION == UART_SELECTION_DEFAULT ? static_cast<UARTSelection>(LT_UART_DEFAULT_SERIAL + 1)
                                                               : CONFIGURED_UART_SELECTION;
  }
#else
  constexpr UARTSelection get_uart() const { return CONFIGURED_UART_SELECTION; }
#endif
#endif
#ifdef USE_LOGGER_CONSOLE
  // Raw bytes on the console port, without log framing; request with logger.request_console()
  // console_write() returns the bytes written: a UART write blocks until all are queued, but a USB write can stop
  // short when the host is not reading (USB Serial/JTAG gives up after 20 ms)
#if defined(USE_ARDUINO) && !defined(USE_ESP32)
  size_t console_write(const uint8_t *data, size_t len) { return this->hw_serial_->write(data, len); }
  bool console_read(uint8_t &byte) {
    int c = this->hw_serial_->read();
    if (c < 0)
      return false;
    byte = c;
    return true;
  }
#elif defined(USE_ESP32)
  size_t console_write(const uint8_t *data, size_t len);
  /// Non-blocking read of one byte; false if none is waiting.
  bool console_read(uint8_t &byte);
#endif
#endif

  /// Set the default log level for this logger.
  void set_log_level(uint8_t level);
#ifdef USE_LOGGER_RUNTIME_TAG_LEVELS
  /// Set the log level of the specified tag.
  void set_log_level(const char *tag, uint8_t log_level);
#endif
#ifdef USE_LOGGER_BOOT_LOG_PER_TAG_LEVELS
  /// Set the boot log level of the specified tag.
  void set_boot_log_level(const char *tag, uint8_t log_level);
#endif
  uint8_t get_log_level() { return this->current_level_; }
  /// The level in force for a tag: its own when one is set, else the default
  uint8_t get_log_level(const char *tag);

  /// Send the lines captured during boot to the listeners and stop capturing; safe to call repeatedly.
  void replay_boot_logs();

  // ========== INTERNAL METHODS ==========
  // (In most use cases you won't need these)
  /// Set up this component.
  void pre_setup();
  void dump_config() override;

  inline uint8_t level_for(const char *tag);
  /// Register a log callback; a [this] lambda is stored in the slot's two words without the heap.
  /// Slots stay InstanceCallback: no zeroing at construction, and the same layout as the deprecated form.
  template<typename F> void add_log_callback([[maybe_unused]] F &&callback) {
#ifdef USE_LOG_LISTENERS
    using Fn = Callback<void(uint8_t, const char *, const char *, size_t)>;
    auto cb = Fn::create(std::forward<F>(callback));
    // An empty callable stored inline (an on_message forwarder) needs no instance word
    constexpr bool no_instance = std::is_empty_v<std::decay_t<F>> && Fn::template fits_inline<F>();
    this->log_callbacks_.push_back(LogCallback{no_instance ? nullptr : cb.ctx_, cb.fn_});
#endif
  }
  ESPDEPRECATED("Pass a [this] lambda to add_log_callback(callback) instead. Removed in 2027.7.0.", "2027.1.0")
  void add_log_callback([[maybe_unused]] void *instance,
                        [[maybe_unused]] void (*fn)(void *, uint8_t, const char *, const char *, size_t)) {
#ifdef USE_LOG_LISTENERS
    this->log_callbacks_.push_back(LogCallback{instance, fn});
#endif
  }

#ifdef USE_LOGGER_LEVEL_LISTENERS
  /// Register a listener for log level changes
  void add_level_listener(LoggerLevelListener *listener) { this->level_listeners_.push_back(listener); }
#endif

  float get_setup_priority() const override { return setup_priority::BUS + 500.0f; }

  void log_vprintf_(uint8_t level, const char *tag, int line, const char *format, va_list args);  // NOLINT
#ifdef USE_ESP8266
  // NOLINTNEXTLINE(readability-identifier-naming)
  void log_vprintf_(uint8_t level, const char *tag, int line, const __FlashStringHelper *format, va_list args);
#endif
  // Copies a line with no '%' without formatting; false means the caller must format it
  bool log_str_(uint8_t level, const char *tag, int line, const char *msg);  // NOLINT
#ifdef USE_ESP8266
  // NOLINTNEXTLINE(readability-identifier-naming)
  void log_str_(uint8_t level, const char *tag, int line, const __FlashStringHelper *msg);
#endif

 protected:
  // RAII guard for recursion flags - sets flag on construction, clears on destruction
  class RecursionGuard {
   public:
    explicit RecursionGuard(bool &flag) : flag_(flag) { flag_ = true; }
    ~RecursionGuard() { flag_ = false; }
    RecursionGuard(const RecursionGuard &) = delete;
    RecursionGuard &operator=(const RecursionGuard &) = delete;
    RecursionGuard(RecursionGuard &&) = delete;
    RecursionGuard &operator=(RecursionGuard &&) = delete;

   private:
    bool &flag_;
  };

#if defined(USE_ESP32) || defined(USE_HOST) || defined(USE_LIBRETINY) || defined(USE_ZEPHYR)
  // Handles non-main thread logging only (~0.1% of calls)
  // thread_name is resolved by the caller from the task handle, avoiding redundant lookups
  void log_vprintf_non_main_thread_(uint8_t level, const char *tag, int line, const char *format, va_list args,
                                    const char *thread_name);
#endif
#ifdef USE_LOGGER_ZEPHYR_CDC_LOOP
  void cdc_loop_();
#endif
  // Bounded per loop() call so tasks that keep logging to a slow console cannot starve the loop (task watchdog)
  static constexpr uint16_t TASK_LOG_MESSAGES_PER_LOOP = 8;
  void process_messages_(uint16_t max_messages = TASK_LOG_MESSAGES_PER_LOOP);
#ifdef USE_LOGGER_WAIT_TX_DONE
  void wait_tx_done_();
#endif
  // msg already ends in a newline
#if defined(USE_ESP8266)
  void write_msg_(const char *msg, uint16_t len);  // Defined in logger_esp8266.cpp
#elif defined(USE_ARDUINO) && !defined(USE_ESP32)
  inline void HOT write_msg_(const char *msg, uint16_t len) { this->hw_serial_->write(msg, len); }
#elif defined(USE_ESP32)
  inline void write_msg_(const char *msg, uint16_t len);  // Defined in logger_esp32.h
#else
  void write_msg_(const char *msg, uint16_t len);
#endif

  // Format a log message with printf-style arguments and write it to a buffer with header, footer, and null terminator
  // thread_name: name of the calling thread/task, or nullptr for main task (callers already know which task they're on)
  inline void HOT format_log_to_buffer_with_terminator_(uint8_t level, const char *tag, int line, const char *format,
                                                        va_list args, LogBuffer &buf, const char *thread_name) {
    buf.write_header(level, tag, line, thread_name);
    buf.format_body(format, args);
  }

#ifdef USE_ESP8266
  // Format a log message with flash string format and write it to a buffer with header, footer, and null terminator
  // ESP8266-only (single-task), thread_name is always nullptr
  inline void HOT format_log_to_buffer_with_terminator_p_(uint8_t level, const char *tag, int line,
                                                          const __FlashStringHelper *format, va_list args,
                                                          LogBuffer &buf) {
    buf.write_header(level, tag, line, nullptr);
    buf.format_body_p(reinterpret_cast<PGM_P>(format), args);
  }
#endif

  // Helper to notify log callbacks
  inline void HOT notify_listeners_(uint8_t level, const char *tag, const LogBuffer &buf) {
#ifdef USE_LOG_LISTENERS
    for (auto &cb : this->log_callbacks_)
      cb.invoke(level, tag, buf.data, buf.pos);
#endif
  }

  // Helper to write log buffer to console (replaces null terminator with newline and writes)
  inline void HOT write_to_console_(LogBuffer &buf) {
    buf.terminate_with_newline();
    this->write_msg_(buf.data, buf.pos);
  }

  // Helper to write log buffer to console if logging is enabled
  inline void HOT ESPHOME_ALWAYS_INLINE write_log_buffer_to_console_(LogBuffer &buf) {
    if (this->baud_rate_ > 0)
      this->write_to_console_(buf);
  }

  // Helper to format and send a log message to both console and listeners
  // Template handles both const char* (RAM) and __FlashStringHelper* (flash) format strings
  // thread_name: name of the calling thread/task, or nullptr for main task
  template<typename FormatType>
  inline void HOT log_message_to_buffer_and_send_(bool &recursion_guard, uint8_t level, const char *tag, int line,
                                                  FormatType format, va_list args, const char *thread_name) {
    RecursionGuard guard(recursion_guard);
    LogBuffer buf{this->tx_buffer_, ESPHOME_LOGGER_TX_BUFFER_SIZE};
#ifdef USE_ESP8266
    if constexpr (std::is_same_v<FormatType, const __FlashStringHelper *>) {
      this->format_log_to_buffer_with_terminator_p_(level, tag, line, format, args, buf);
    } else
#endif
    {
      this->format_log_to_buffer_with_terminator_(level, tag, line, format, args, buf, thread_name);
    }
#ifdef USE_LOGGER_BOOT_LOG_BUFFER
    if (!this->boot_log_done_)
      this->boot_log_capture_(level, tag, buf);
#endif
    this->notify_listeners_(level, tag, buf);
    this->write_log_buffer_to_console_(buf);
  }

  inline void send_unformatted_line_(uint8_t level, const char *tag, LogBuffer &buf);

  // True on the task that runs the main loop, and always on single-task platforms
  inline bool HOT is_main_task_() const {
#if defined(USE_ESP32) || defined(USE_LIBRETINY)
    return xTaskGetCurrentTaskHandle() == this->main_task_;
#elif defined(USE_ZEPHYR)
    return k_current_get() == this->main_task_;
#elif defined(USE_HOST)
    return pthread_equal(pthread_self(), this->main_thread_);
#else
    return true;
#endif
  }

#ifdef USE_ESPHOME_TASK_LOG_BUFFER
  // Helper to format a pre-formatted message from the task log buffer and notify listeners
  inline void HOT format_buffered_message_and_notify_(uint8_t level, const char *tag, uint16_t line,
                                                      const char *thread_name, const char *text, uint16_t text_length,
                                                      LogBuffer &buf) {
    buf.write_header(level, tag, line, thread_name);
    buf.write_body(text, text_length);
#ifdef USE_LOGGER_BOOT_LOG_BUFFER
    if (!this->boot_log_done_)
      this->boot_log_capture_(level, tag, buf);
#endif
    this->notify_listeners_(level, tag, buf);
  }
#endif

#ifndef USE_HOST
  const LogString *get_uart_selection_();
#endif

#ifdef USE_LOGGER_BOOT_LOG_BUFFER
  /// Copy a formatted line at or above the boot log level (outer ANSI codes stripped) into the boot log buffer.
  void boot_log_capture_(uint8_t level, const char *tag, const LogBuffer &buf);
  inline uint8_t boot_level_for_(const char *tag);
#endif

  // Group 4-byte aligned members first
  uint32_t baud_rate_;
#if defined(USE_ARDUINO) && !defined(USE_ESP32)
  Stream *hw_serial_{nullptr};
#endif
#if defined(USE_ZEPHYR)
  void dump_crash_();
#ifdef USE_BOOTLOADER_ADAFRUIT
  void dump_bootloader_();
#endif
  const device *uart_dev_{nullptr};
#endif
#if defined(USE_ESP32) || defined(USE_LIBRETINY) || defined(USE_ZEPHYR)
  void *main_task_{nullptr};  // Main thread/task for fast path comparison
#endif
#ifdef USE_HOST
  pthread_t main_thread_{};  // Main thread for pthread_equal() comparison
#endif
#if defined(USE_ESP32) || defined(USE_HOST)
  // Non-main task recursion guard (pthread TLS)
  pthread_key_t log_recursion_key_;
#endif

  // Large objects (internally aligned)
#ifdef USE_LOGGER_BOOT_LOG_PER_TAG_LEVELS
  std::map<const char *, uint8_t, CStrCompare> boot_log_levels_{};
#endif
#ifdef USE_LOGGER_RUNTIME_TAG_LEVELS
  std::map<const char *, uint8_t, CStrCompare> log_levels_{};
#endif
#ifdef USE_LOG_LISTENERS
  StaticVector<LogCallback, ESPHOME_LOG_MAX_LISTENERS>
      log_callbacks_;  // Log message callbacks (API, MQTT, syslog, etc.)
#endif
#ifdef USE_LOGGER_LEVEL_LISTENERS
  std::vector<LoggerLevelListener *> level_listeners_;  // Log level change listeners
#endif
  // Group smaller types together at the end
#ifdef USE_LOGGER_BOOT_LOG_BUFFER
  uint16_t boot_log_pos_{0};      // Bytes used in boot_log_buffer_
  uint16_t boot_log_dropped_{0};  // Lines that did not fit
  bool boot_log_done_{false};     // Set on first replay; stops further capture
#endif
  uint8_t current_level_{ESPHOME_LOG_LEVEL_VERY_VERBOSE};
  bool main_task_recursion_guard_{false};  // Guards tx_buffer_ on the main loop
#ifdef USE_LIBRETINY
  bool non_main_task_recursion_guard_{false};  // Shared guard for all non-main tasks on LibreTiny
#endif

  // Large buffers placed last to keep frequently-accessed member offsets small
  char tx_buffer_[ESPHOME_LOGGER_TX_BUFFER_SIZE + 1];  // +1 for null terminator
#ifdef USE_ESPHOME_TASK_LOG_BUFFER
  logger::TaskLogBuffer log_buffer_;  // Embedded in Logger (no separate heap allocation)
#endif
#ifdef USE_LOGGER_BOOT_LOG_BUFFER
  char boot_log_buffer_[ESPHOME_LOGGER_BOOT_LOG_BUFFER_SIZE];  // BootLogRecord headers each followed by their text
#endif

  // --- get_thread_name_ overloads (per-platform) ---

#if defined(USE_ESP32) || defined(USE_LIBRETINY)
  // Primary overload - takes a task handle directly to avoid redundant xTaskGetCurrentTaskHandle() calls
  // when the caller already has the handle (e.g. from the main task check in log_vprintf_)
  const char *get_thread_name_(TaskHandle_t task) {
    if (task == this->main_task_) {
      return nullptr;  // Main task
    }
#if defined(USE_ESP32)
    return pcTaskGetName(task);
#elif defined(USE_LIBRETINY)
    return pcTaskGetTaskName(task);
#endif
  }

  // Convenience overload - gets the current task handle and delegates
  const char *HOT get_thread_name_() { return this->get_thread_name_(xTaskGetCurrentTaskHandle()); }

#elif defined(USE_HOST)
  // Takes a caller-provided buffer for the thread name (stack-allocated for thread safety)
  const char *HOT get_thread_name_(std::span<char> buff) {
    pthread_t current_thread = pthread_self();
    if (pthread_equal(current_thread, main_thread_)) {
      return nullptr;  // Main thread
    }
    // For non-main threads, get the thread name into the caller-provided buffer
    if (pthread_getname_np(current_thread, buff.data(), buff.size()) == 0) {
      return buff.data();
    }
    return nullptr;
  }

#elif defined(USE_ZEPHYR)
  const char *HOT get_thread_name_(std::span<char> buff, k_tid_t current_task = nullptr) {
    if (current_task == nullptr) {
      current_task = k_current_get();
    }
    if (current_task == main_task_) {
      return nullptr;  // Main task
    }
    const char *name = k_thread_name_get(current_task);
    if (name) {
      // zephyr print task names only if debug component is present
      return name;
    }
    std::snprintf(buff.data(), buff.size(), "%p", current_task);
    return buff.data();
  }
#endif

  // --- Non-main task recursion guards (per-platform) ---

#if defined(USE_ESP32) || defined(USE_HOST)
  // RAII guard for non-main task recursion using pthread TLS
  class NonMainTaskRecursionGuard {
   public:
    explicit NonMainTaskRecursionGuard(pthread_key_t key) : key_(key) {
      pthread_setspecific(this->key_, reinterpret_cast<void *>(1));
    }
    ~NonMainTaskRecursionGuard() { pthread_setspecific(this->key_, nullptr); }
    NonMainTaskRecursionGuard(const NonMainTaskRecursionGuard &) = delete;
    NonMainTaskRecursionGuard &operator=(const NonMainTaskRecursionGuard &) = delete;
    NonMainTaskRecursionGuard(NonMainTaskRecursionGuard &&) = delete;
    NonMainTaskRecursionGuard &operator=(NonMainTaskRecursionGuard &&) = delete;

   private:
    pthread_key_t key_;
  };

  // Check if non-main task is already in recursion (via TLS)
  inline bool HOT is_non_main_task_recursive_() const {
    return pthread_getspecific(this->log_recursion_key_) != nullptr;
  }

  // Create RAII guard for non-main task recursion
  inline NonMainTaskRecursionGuard make_non_main_task_guard_() {
    return NonMainTaskRecursionGuard(this->log_recursion_key_);
  }

#elif defined(USE_LIBRETINY)
  // No FreeRTOS TLS on LibreTiny: all non-main tasks share one guard
  inline bool HOT is_non_main_task_recursive_() const { return this->non_main_task_recursion_guard_; }
  inline RecursionGuard make_non_main_task_guard_() { return RecursionGuard(this->non_main_task_recursion_guard_); }

#elif defined(USE_ZEPHYR)
  // Thread-local guard (__thread)
  inline bool HOT is_non_main_task_recursive_() const { return non_main_task_recursion_guard; }
  inline RecursionGuard make_non_main_task_guard_() { return RecursionGuard(non_main_task_recursion_guard); }
#endif
};
extern Logger *global_logger;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// Log callback of an on_message automation: calls FN(level, tag, message) for lines at LEVEL or more severe.
template<uint8_t LEVEL, auto FN> struct OnMessageForwarder {
  void operator()(uint8_t level, const char *tag, const char *message, size_t /*message_len*/) const {
    if (level > LEVEL)
      return;
#ifdef ESPHOME_DEBUG_SCHEDULER
    // The scheduler (and time_64's rollover line) log these with a lock held: an automation that schedules would
    // re-enter it, and its own timers would log again and trigger it forever. Their errors are skipped too.
    if (tag == SCHEDULER_LOG_TAG)
      return;
#ifndef USE_NATIVE_64BIT_TIME
    if (tag == TIME_64_LOG_TAG)
      return;
#endif
#endif
#ifdef USE_ESP8266
    // User lambdas may strcmp the tag, which may be in PROGMEM. Each automation has its own copy so one
    // that suspends (delay) still sees a valid tag.
    static char ram_tag[MAX_TAG_LENGTH + 1];
    buf_append_str_p(ram_tag, sizeof(ram_tag), 0, tag);
    tag = ram_tag;
#endif
    FN(level, tag, message);
  }
};

#ifdef USE_CRASH_HANDLER
/// Whether a crash record from before this boot is waiting to be reported
bool crash_log_pending();
/// Log the previous crash for a client that just subscribed to the logs. On the ESP32 the record
/// is kept until a client has seen it, so this call also clears it there.
void log_crash_to_client();
#endif

}  // namespace esphome::logger

// ESP32 inline write_msg_(), included after the Logger class definition is complete
#ifdef USE_ESP32
#include "logger_esp32.h"
#endif
