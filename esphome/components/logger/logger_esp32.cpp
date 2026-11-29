#ifdef USE_ESP32
#include "logger.h"

#include "esphome/components/esp32/crash_handler.h"
#include <esp_log.h>
#include <esp_idf_version.h>

#include <driver/uart.h>
#include <soc/soc_caps.h>

#ifdef USE_LOGGER_UART_SELECTION_USB_SERIAL_JTAG
#include <driver/usb_serial_jtag.h>
#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 3, 0)
#include <esp_vfs_dev.h>
#include <esp_vfs_usb_serial_jtag.h>
#else
#include <driver/usb_serial_jtag_vfs.h>
#endif
#endif
// The logger accepts USB_CDC on targets without USB OTG (C3, C6, H2, ...), where IDF has no CDC console
#if defined(USE_LOGGER_CONSOLE) && defined(USE_LOGGER_UART_SELECTION_USB_CDC) && defined(CONFIG_ESP_CONSOLE_USB_CDC)
#include <esp_private/usb_console.h>
#endif
#if defined(CONFIG_PM_ENABLE) && defined(CONFIG_FREERTOS_USE_TICKLESS_IDLE) && \
    (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0))
#include "esp_sleep.h"
#endif
#include "freertos/FreeRTOS.h"

#include <algorithm>
#include <fcntl.h>
#include <cstdint>
#include <cstdio>

#include "esphome/core/log.h"

namespace esphome::logger {

ESPHOME_LOG_TAG(TAG, "logger");

#ifdef USE_LOGGER_UART_SELECTION_USB_SERIAL_JTAG
// The ring buffer rejects an item larger than itself; half-size chunks fit once the previous one drains.
static constexpr size_t USB_SERIAL_JTAG_TX_BUFFER_SIZE = 512;
static bool usb_serial_jtag_tx_blocked = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// IDF usbjtag_tx_char_via_driver policy, per chunk: skip with no host,
// wait 50 ms once when full, then drop until a write succeeds.
void write_usb_serial_jtag_line(const char *msg, size_t len) {
  if (!usb_serial_jtag_is_connected())
    return;
  for (const char *p = msg, *end = msg + len; p < end;) {
    const size_t chunk = std::min<size_t>(end - p, USB_SERIAL_JTAG_TX_BUFFER_SIZE / 2);
    int written = usb_serial_jtag_write_bytes(p, chunk, 0);
    if (written == 0 && !usb_serial_jtag_tx_blocked)
      written = usb_serial_jtag_write_bytes(p, chunk, pdMS_TO_TICKS(50));
    usb_serial_jtag_tx_blocked = written == 0;
    if (usb_serial_jtag_tx_blocked) {
      if (p != msg)
        usb_serial_jtag_write_bytes("\n", 1, 0);  // end the partly sent line
      return;
    }
    p += chunk;
  }
}

static bool init_usb_serial_jtag() {
  setvbuf(stdin, NULL, _IONBF, 0);  // Disable buffering on stdin

#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 3, 0)
  // Minicom, screen, idf_monitor send CR when ENTER key is pressed
  esp_vfs_dev_usb_serial_jtag_set_rx_line_endings(ESP_LINE_ENDINGS_CR);
  // Move the caret to the beginning of the next line on '\n'
  esp_vfs_dev_usb_serial_jtag_set_tx_line_endings(ESP_LINE_ENDINGS_CRLF);
#else
  // Minicom, screen, idf_monitor send CR when ENTER key is pressed
  usb_serial_jtag_vfs_set_rx_line_endings(ESP_LINE_ENDINGS_CR);
  // Move the caret to the beginning of the next line on '\n'
  usb_serial_jtag_vfs_set_tx_line_endings(ESP_LINE_ENDINGS_CRLF);
#endif

  // Enable non-blocking mode on stdin and stdout
  fcntl(fileno(stdout), F_SETFL, 0);
  fcntl(fileno(stdin), F_SETFL, 0);

  usb_serial_jtag_driver_config_t usb_serial_jtag_config{};
  // ESP-IDF requires more than one 64-byte packet; stdin reads this ring too, so a stdin reader calls request_console()
  uint32_t rx_buffer_size = 65;
#ifdef USE_LOGGER_CONSOLE
  rx_buffer_size = std::max<uint32_t>(rx_buffer_size, ESPHOME_LOGGER_CONSOLE_RX_BUFFER_SIZE);
#endif
  usb_serial_jtag_config.rx_buffer_size = rx_buffer_size;
  usb_serial_jtag_config.tx_buffer_size = USB_SERIAL_JTAG_TX_BUFFER_SIZE;

  esp_err_t ret = ESP_OK;
  // Install USB-SERIAL-JTAG driver for interrupt-driven reads and writes
  ret = usb_serial_jtag_driver_install(&usb_serial_jtag_config);
  if (ret != ESP_OK) {
    return false;
  }

  // Tell vfs to use usb-serial-jtag driver
#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 3, 0)
  esp_vfs_usb_serial_jtag_use_driver();
#else
  usb_serial_jtag_vfs_use_driver();
#endif
  return true;
}
#endif

#if !defined(USE_LOGGER_UART_SELECTION_USB_CDC) && !defined(USE_LOGGER_UART_SELECTION_USB_SERIAL_JTAG)
static void init_uart(uart_port_t uart_num, uint32_t baud_rate, int tx_buffer_size) {
  uart_config_t uart_config{};
  uart_config.baud_rate = (int) baud_rate;
  uart_config.data_bits = UART_DATA_8_BITS;
  uart_config.parity = UART_PARITY_DISABLE;
  uart_config.stop_bits = UART_STOP_BITS_1;
  uart_config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
#if SOC_UART_SUPPORT_XTAL_CLK
  uart_config.source_clk = UART_SCLK_XTAL;
#else
  uart_config.source_clk = UART_SCLK_DEFAULT;
#endif
  uart_param_config(uart_num, &uart_config);
  // ESP-IDF requires rx_buffer_size > UART_HW_FIFO_LEN (128 bytes); only console users read this port.
  int rx_buffer_size = UART_HW_FIFO_LEN(uart_num) + 1;
#ifdef USE_LOGGER_CONSOLE
  rx_buffer_size = std::max(rx_buffer_size, ESPHOME_LOGGER_CONSOLE_RX_BUFFER_SIZE);
#endif
  uart_driver_install(uart_num, rx_buffer_size, tx_buffer_size, 0, nullptr, 0);
#if defined(CONFIG_PM_ENABLE) && defined(CONFIG_FREERTOS_USE_TICKLESS_IDLE) && \
    (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0))
  // Always flush before going to light sleep. Could be disabled for devices
  // without TOP_PD or if source_clk = UART_SCLK_RTC
  esp_sleep_set_console_uart_handling_mode(ESP_SLEEP_ALWAYS_FLUSH_UART);
#endif
}
#endif

// get_uart_num() and pre_setup() cast the selection straight to a port
static_assert(static_cast<int>(UART_SELECTION_UART0) == static_cast<int>(UART_NUM_0) &&
              static_cast<int>(UART_SELECTION_UART1) == static_cast<int>(UART_NUM_1));
#ifdef USE_ESP32_VARIANT_ESP32
static_assert(static_cast<int>(UART_SELECTION_UART2) == static_cast<int>(UART_NUM_2));
#endif

#ifdef USE_LOGGER_WAIT_TX_DONE
void Logger::wait_tx_done_() {
  // A restart or deep sleep does not wait for the driver's TX buffer
  if (this->baud_rate_ == 0)
    return;
#ifdef USE_LOGGER_UART_SELECTION_USB_SERIAL_JTAG
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0)
  if (usb_serial_jtag_is_connected())
    usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(100));
#endif
#else
  uart_wait_tx_done(this->get_uart_num(), pdMS_TO_TICKS(100));
#endif
}
#endif

void Logger::pre_setup() {
  if (this->baud_rate_ > 0) {
#ifdef USE_LOGGER_UART_SELECTION_USB_SERIAL_JTAG
    // Install fails only on OOM at boot; without a driver, write_bytes logs an error per call
    if (!init_usb_serial_jtag())
      this->baud_rate_ = 0;
#elif !defined(USE_LOGGER_UART_SELECTION_USB_CDC)
    init_uart(this->get_uart_num(), this->baud_rate_, ESPHOME_LOGGER_TX_BUFFER_SIZE);
#endif
  }

  global_logger = this;
  esp_log_set_vprintf(esp_idf_log_vprintf_);

  ESP_LOGI(TAG, "Log initialized");
#ifdef USE_ESP32_CRASH_HANDLER
  esp32::crash_handler_log();
#endif
}

#ifdef USE_LOGGER_CONSOLE
size_t Logger::console_write(const uint8_t *data, size_t len) {
  int written = 0;
#if defined(USE_LOGGER_UART_SELECTION_USB_CDC)
#ifdef CONFIG_ESP_CONSOLE_USB_CDC  // keep: not set without USB OTG, see the include above
  written = esp_usb_console_write_buf(reinterpret_cast<const char *>(data), len);
#endif
#elif defined(USE_LOGGER_UART_SELECTION_USB_SERIAL_JTAG)
  written = usb_serial_jtag_write_bytes(data, len, pdMS_TO_TICKS(20));
#else
  written = uart_write_bytes(this->get_uart_num(), data, len);
#endif
  return written > 0 ? written : 0;
}

bool Logger::console_read(uint8_t &byte) {
#if defined(USE_LOGGER_UART_SELECTION_USB_CDC)
#ifdef CONFIG_ESP_CONSOLE_USB_CDC  // keep: not set without USB OTG, see the include above
  return esp_usb_console_available_for_read() && esp_usb_console_read_buf(reinterpret_cast<char *>(&byte), 1) == 1;
#else
  return false;
#endif
#elif defined(USE_LOGGER_UART_SELECTION_USB_SERIAL_JTAG)
  return usb_serial_jtag_read_bytes(&byte, 1, 0) > 0;
#else
  return uart_read_bytes(this->get_uart_num(), &byte, 1, 0) > 0;
#endif
}
#endif

#ifdef USE_CRASH_HANDLER
bool crash_log_pending() { return esp32::crash_handler_has_data(); }
void log_crash_to_client() {
  // A level that drops the lines would throw the record away unseen; keep it for a client that can see it
  if (global_logger->get_log_level(esp32::CRASH_LOG_TAG) < ESPHOME_LOG_LEVEL_ERROR)
    return;
  esp32::crash_handler_log();
  esp32::crash_handler_clear();
}
#endif

}  // namespace esphome::logger

// The version guard keeps builds that define USE_ESP32_LOG_V2 unconditionally (static analysis) off
// IDF log headers that only 6.1 and later have
#if defined(USE_ESP32_LOG_V2) && ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 1, 0)
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 2, 0)
#include <esp_log_message.h>
#else
#include <esp_private/log_message.h>
#endif
#include <esp_log_write.h>
#include <esp_rom_sys.h>

namespace esphome::logger {

// IDF levels NONE=0 E=1 W=2 I=3 D=4 V=5; ESPHome inserts CONFIG at 4
static inline uint8_t idf_to_esphome_level(uint8_t idf_level) {
  if (idf_level <= 3)
    return idf_level;
  return idf_level >= 5 ? ESPHOME_LOG_LEVEL_VERBOSE : ESPHOME_LOG_LEVEL_DEBUG;
}

// Console output without the logger hook: early boot and constrained env
// (fwrite locks crash during PHY init on USB JTAG). Cold path.
static void __attribute__((noinline)) esp_log_format_direct(esp_log_msg_t *message) {
  // Constrained-env stacks are small; enough for IDF's own one-liners
  char stack_buf[256];
  LogBuffer buf{stack_buf, sizeof(stack_buf)};
  buf.write_header(idf_to_esphome_level(message->config.opts.log_level), message->tag ? message->tag : "esp-idf", 0,
                   nullptr);
  buf.format_body(message->format, message->args);
  esp_rom_printf("%s\n", stack_buf);
}

}  // namespace esphome::logger

extern "C" {
// Replaces liblog's formatter, which calls the vprintf hook 3x per message
// (header, body, newline). --wrap because a strong definition collides:
// liblog resolves the symbol within its own archive. Not IRAM_ATTR: cache-off
// callers bypass esp_log() under CONSTRAINED_ENV_SAFE=n.
void __wrap_esp_log_format(esp_log_msg_t *message) {  // NOLINT
  extern vprintf_like_t esp_log_vprint_func;
  if (esp_log_vprint_func == &esphome::esp_idf_log_vprintf_) [[likely]] {
    if (message->config.opts.constrained_env) [[unlikely]] {
      esphome::logger::esp_log_format_direct(message);
      return;
    }
    // Call the logger directly with V2's separate tag and severity so lines
    // render as e.g. "[E][wifi]:"; the hook signature cannot carry them.
    // global_logger is set before the hook is installed (pre_setup above).
    esphome::logger::global_logger->log_vprintf_(esphome::logger::idf_to_esphome_level(message->config.opts.log_level),
                                                 message->tag ? message->tag : "esp-idf", 0, message->format,
                                                 message->args);
    return;
  }
  extern int vprintf(const char *, __gnuc_va_list);  // NOLINT
  if (esp_log_vprint_func == &vprintf || message->config.opts.constrained_env) {
    // No hook yet (early boot) or constrained env: direct console output
    esphome::logger::esp_log_format_direct(message);
    return;
  }
  // Custom hook via esp_log_set_vprintf: forward the body as-is
  esp_log_vprint_func(message->format, message->args);
}
}  // extern "C"
#endif  // USE_ESP32_LOG_V2 && IDF >= 6.1
#endif
