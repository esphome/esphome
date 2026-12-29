#ifdef USE_LIBRETINY

#include "esphome/core/application.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "uart_component_libretiny.h"

#include "esphome/components/libretiny/core.h"

#ifdef USE_LOGGER
#include "esphome/components/logger/logger.h"
#endif

#if LT_ARD_HAS_SOFTSERIAL
#include <SoftwareSerial.h>
#endif

#ifdef USE_UART_LOAD_SETTINGS
#if defined(USE_BK72XX) || defined(USE_LN882X)
#include <sdk_private.h>
#endif
#ifdef USE_LN882X
// The SDK's open port handles (components/serial/serial.c), declared as in libretiny/core.cpp; not in its header.
extern "C" Serial_t *serial_handles[SER_PORT_NUM];
#endif
#endif  // USE_UART_LOAD_SETTINGS

namespace esphome::uart {

ESPHOME_LOG_TAG(TAG, "uart");

static const char *const UART_TYPE[] = {
    "hardware",
    "software",
};

// Port whose default pins match, for a board codegen has no pin data for; PIN_INVALID means not configured.
static int8_t default_port(pin_size_t tx, pin_size_t rx) {
#if LT_HW_UART0
  if ((tx == PIN_INVALID || tx == PIN_SERIAL0_TX) && (rx == PIN_INVALID || rx == PIN_SERIAL0_RX))
    return 0;
#endif
#if LT_HW_UART1
  if ((tx == PIN_INVALID || tx == PIN_SERIAL1_TX) && (rx == PIN_INVALID || rx == PIN_SERIAL1_RX))
    return 1;
#endif
#if LT_HW_UART2
  if ((tx == PIN_INVALID || tx == PIN_SERIAL2_TX) && (rx == PIN_INVALID || rx == PIN_SERIAL2_RX))
    return 2;
#endif
  return -1;
}

static SerialClass *hardware_serial(int8_t port) {
  switch (port) {
#if LT_HW_UART0
    case 0:
      return &Serial0;
#endif
#if LT_HW_UART1
    case 1:
      return &Serial1;
#endif
#if LT_HW_UART2
    case 2:
      return &Serial2;
#endif
    default:
      return nullptr;
  }
}

uint16_t LibreTinyUARTComponent::get_config() {
  uint16_t config = 0;

  switch (this->parity_) {
    case UART_CONFIG_PARITY_NONE:
      config |= SERIAL_PARITY_NONE;
      break;
    case UART_CONFIG_PARITY_EVEN:
      config |= SERIAL_PARITY_EVEN;
      break;
    case UART_CONFIG_PARITY_ODD:
      config |= SERIAL_PARITY_ODD;
      break;
    default:
      break;
  }

  config |= (this->data_bits_ - 4) << 8;
  config |= 0x10 + (this->stop_bits_ - 1) * 0x20;

  return config;
}

bool LibreTinyUARTComponent::open_hardware_port_([[maybe_unused]] pin_size_t tx_pin,
                                                 [[maybe_unused]] pin_size_t rx_pin) {
  SerialClass *hardware = hardware_serial(this->hardware_idx_);
  if (hardware == nullptr)
    return false;
  // LN882x: the port needs its SDK handle, at boot and after an end()
  if (!libretiny::ensure_serial_handle(this->hardware_idx_))
    return false;
#ifdef USE_UART_LOAD_SETTINGS
  this->port_baud_rate_ = this->baud_rate_;
#endif
#ifdef USE_UART_LIBRETINY_PIN_ROUTING
  // Routes a port with pin choices to the configured pins (LibreTiny 1.12+, checked in codegen). setPins()
  // replaces a left-out pin (PIN_INVALID) with the port's default, so default-pin ports start as before.
  hardware->begin(this->baud_rate_, this->get_config(), rx_pin, tx_pin);
#else
  hardware->begin(this->baud_rate_, this->get_config());
#endif
  // begin() returns nothing: pins it rejects leave the port without its buffer, which operator bool
  // reports (LibreTiny cores/common/arduino/libraries/api/Serial/Serial.h)
  const bool opened = static_cast<bool>(*hardware);
#ifdef USE_LIBRETINY_VARIANT_RTL8710B
  if (opened)
    this->enable_rx_();
#endif
#if defined(USE_UART_LOAD_SETTINGS) && (defined(USE_LN882X) || defined(USE_RTL87XX))
  // Framing from the YAML or from a change made while a break held the port is not applied either
  this->keep_supported_framing_();
#endif
  return opened;
}

void LibreTinyUARTComponent::setup() {
  const pin_size_t tx_pin = this->tx_pin_ == nullptr ? PIN_INVALID : this->tx_pin_->get_pin();
  const pin_size_t rx_pin = this->rx_pin_ == nullptr ? PIN_INVALID : this->rx_pin_->get_pin();

  auto should_fallback_to_software_serial = [&]() -> bool {
    auto has_flags = [](InternalGPIOPin *pin, const gpio::Flags mask) -> bool {
      return pin && (pin->get_flags() & mask) != gpio::Flags::FLAG_NONE;
    };
    if (has_flags(this->tx_pin_,
                  gpio::Flags::FLAG_OPEN_DRAIN | gpio::Flags::FLAG_PULLUP | gpio::Flags::FLAG_PULLDOWN) ||
        has_flags(this->rx_pin_,
                  gpio::Flags::FLAG_OPEN_DRAIN | gpio::Flags::FLAG_PULLUP | gpio::Flags::FLAG_PULLDOWN)) {
#if LT_ARD_HAS_SOFTSERIAL
      ESP_LOGI(TAG, "Pins have flags set. Using Software Serial");
      return true;
#else
      ESP_LOGW(TAG, "Pin flags are set but not supported for hardware serial. Ignoring");
#endif
    }
    return false;
  };

  // Codegen picks the port from the board's pin lists; a board it has no pin data for matches the defaults here.
  if (this->hardware_idx_ < 0)
    this->hardware_idx_ = default_port(tx_pin, rx_pin);
  SerialClass *hardware = should_fallback_to_software_serial() ? nullptr : hardware_serial(this->hardware_idx_);
  if (hardware != nullptr) {
    this->serial_ = hardware;
    if (!this->open_hardware_port_(tx_pin, rx_pin))
      this->mark_failed(LOG_STR("Hardware UART could not be opened"));
    return;
  }
  this->hardware_idx_ = -1;

#if LT_ARD_HAS_SOFTSERIAL
  if (this->rx_pin_) {
    this->rx_pin_->setup();
  }
  if (this->tx_pin_ && this->rx_pin_ != this->tx_pin_) {
    this->tx_pin_->setup();
  }
  bool tx_inverted = tx_pin_ != nullptr && tx_pin_->is_inverted();
  bool rx_inverted = rx_pin_ != nullptr && rx_pin_->is_inverted();
  this->serial_ = new SoftwareSerial(rx_pin, tx_pin, rx_inverted || tx_inverted);
  this->serial_->begin(this->baud_rate_, this->get_config());
#else
  this->serial_ = &Serial;
  ESP_LOGE(TAG, "  SoftwareSerial is not implemented for this chip. Only hardware pins are supported:");
#if LT_HW_UART0
  ESP_LOGE(TAG, "    TX=%u, RX=%u", PIN_SERIAL0_TX, PIN_SERIAL0_RX);
#endif
#if LT_HW_UART1
  ESP_LOGE(TAG, "    TX=%u, RX=%u", PIN_SERIAL1_TX, PIN_SERIAL1_RX);
#endif
#if LT_HW_UART2
  ESP_LOGE(TAG, "    TX=%u, RX=%u", PIN_SERIAL2_TX, PIN_SERIAL2_RX);
#endif
  this->mark_failed(LOG_STR("SoftwareSerial is not implemented for this chip."));
#endif
}

void LibreTinyUARTComponent::dump_config() {
  bool is_software = this->hardware_idx_ == -1;
  ESP_LOGCONFIG(TAG,
                "UART Bus:\n"
                "  Type: %s",
                UART_TYPE[is_software]);
  if (!is_software) {
    ESP_LOGCONFIG(TAG, "  Port number: %d", this->hardware_idx_);
  }
  LOG_PIN("  TX Pin: ", tx_pin_);
  LOG_PIN("  RX Pin: ", rx_pin_);
  if (this->rx_pin_ != nullptr) {
    ESP_LOGCONFIG(TAG, "  RX Buffer Size: %u", this->rx_buffer_size_);
  }
  ESP_LOGCONFIG(TAG,
                "  Baud Rate: %" PRIu32 " baud\n"
                "  Data Bits: %u\n"
                "  Parity: %s\n"
                "  Stop bits: %u",
                this->baud_rate_, this->data_bits_, LOG_STR_ARG(parity_to_str(this->parity_)), this->stop_bits_);
  this->check_logger_conflict();
}

// A closed port has no buffer, nothing goes to it
void LibreTinyUARTComponent::write_array(const uint8_t *data, size_t len) {
  if (this->port_closed_())
    return;
  this->serial_->write(data, len);
#ifdef USE_UART_DEBUGGER
  for (size_t i = 0; i < len; i++) {
    this->debug_callback_.call(UART_DIRECTION_TX, data[i]);
  }
#endif
}

bool LibreTinyUARTComponent::peek_byte(uint8_t *data) {
  if (this->port_closed_() || !this->check_read_timeout_())
    return false;
  *data = this->serial_->peek();
  return true;
}

bool LibreTinyUARTComponent::read_array(uint8_t *data, size_t len) {
  if (this->port_closed_() || !this->check_read_timeout_(len))
    return false;
  this->serial_->readBytes(data, len);
#ifdef USE_UART_DEBUGGER
  for (size_t i = 0; i < len; i++) {
    this->debug_callback_.call(UART_DIRECTION_RX, data[i]);
  }
#endif
  return true;
}

size_t LibreTinyUARTComponent::available() { return this->port_closed_() ? 0 : this->serial_->available(); }
UARTFlushResult LibreTinyUARTComponent::flush() {
  if (this->port_closed_())
    return UARTFlushResult::UART_FLUSH_RESULT_FAILED;
  ESP_LOGVV(TAG, "    Flushing");
  this->serial_->flush();
  return UARTFlushResult::UART_FLUSH_RESULT_ASSUMED_SUCCESS;
}

void LibreTinyUARTComponent::check_logger_conflict() {
#ifdef USE_LOGGER
  if (this->hardware_idx_ == -1 || logger::global_logger->get_baud_rate() == 0) {
    return;
  }

  if (this->serial_ == logger::global_logger->get_hw_serial()) {
    ESP_LOGW(TAG, "  You're using the same serial port for logging and the UART component. Please "
                  "disable logging over the serial port by setting logger->baud_rate to 0.");
  }
#endif
}

#ifdef USE_UART_TX_BREAK
bool LibreTinyUARTComponent::set_tx_break(bool enable) {
  if (this->tx_pin_ == nullptr || this->serial_ == nullptr || this->is_failed())
    return false;
  SerialClass *hardware = hardware_serial(this->hardware_idx_);
  // software serial sends from a timer and its flush() does not wait for TX: the pin cannot be held
  if (hardware == nullptr)
    return false;
  // a hardware port does not invert its TX signal, the pin level would be the idle level
  if (this->tx_pin_->is_inverted())
    return false;
#ifdef USE_LOGGER
  // a logger that writes to this port would use it while it is closed
  if (logger::global_logger->get_baud_rate() != 0 && this->serial_ == logger::global_logger->get_hw_serial())
    return false;
#endif
  if (enable) {
    // the Arduino API has no break: the port is closed and the pin driven as a GPIO,
    // also after a failed reopen, whose begin() may have taken the pin
    if (!this->tx_break_)
      hardware->end();
    this->tx_break_ = true;
    this->tx_pin_->setup();
    this->tx_pin_->digital_write(false);
    return true;
  }
  if (!this->tx_break_)
    return true;
#ifndef USE_BK72XX
  // BK72xx: giving the pin back pulls it down, so it stays low until the port drives it: one edge
  this->tx_pin_->digital_write(true);
#endif
  // The GPIO driver gives the pin back: RTL8720C begin() cannot take a pin it still holds,
  // and LibreTiny would skip the setup of the next break for a pin on record as an output
  const pin_size_t tx_pin = this->tx_pin_->get_pin();
  pinModeRemove(tx_pin, PIN_GPIO);
  // the break stays on record until the port is open: a retry opens it again
  if (!this->open_hardware_port_(tx_pin, this->rx_pin_ == nullptr ? PIN_INVALID : this->rx_pin_->get_pin()))
    return false;
  this->tx_break_ = false;
  return true;
}
#endif

// Kept last: a log call past line 255 needs a literal for its line number, which would grow every build
#ifdef USE_LIBRETINY_VARIANT_RTL8710B
// The SDK's headers bring in CMSIS assembly clang cannot parse, so its UARTs are used at their addresses:
// UART0, UART1 and the log UART, in LibreTiny's port order (as in its port/printf.c).
static constexpr uintptr_t RTL8710B_UART_BASES[] = {0x40040000, 0x40040400, 0x40003000};

// SDK functions in ROM (rtl8711b_uart.h), declared here for the same reason
// NOLINTBEGIN(readability-identifier-naming,clang-diagnostic-unknown-attributes) - SDK names, ARM-only attribute
extern "C" __attribute__((long_call)) void UART_RxCmd(void *uart, uint32_t new_state);
extern "C" __attribute__((long_call)) void UART_INTConfig(void *uart, uint32_t uart_it, uint32_t new_state);
// NOLINTEND(readability-identifier-naming,clang-diagnostic-unknown-attributes)
static constexpr uint32_t RTL8710B_ENABLE = 1;
static constexpr uint32_t RTL8710B_UART_IER_ERBI = 1u << 0;  // received data available interrupt

// The core's configure() resets the UART, which turns off RX and its interrupt that begin() turned on
// (https://github.com/libretiny-eu/libretiny/issues/470): turn them back on the way begin() does.
void LibreTinyUARTComponent::enable_rx_() {
  if (this->rx_pin_ == nullptr)
    return;
  // NOLINTNEXTLINE(performance-no-int-to-ptr) - MMIO base
  void *uart = reinterpret_cast<void *>(RTL8710B_UART_BASES[this->hardware_idx_]);
  UART_RxCmd(uart, RTL8710B_ENABLE);
  UART_INTConfig(uart, RTL8710B_UART_IER_ERBI, RTL8710B_ENABLE);
}
#endif

#if defined(USE_UART_LOAD_SETTINGS) && defined(USE_LIBRETINY_VARIANT_RTL8710B)
static constexpr uintptr_t RTL8710B_UART_LSR_OFFSET = 0x14;
static constexpr uint32_t RTL8710B_UART_LSR_TEMT = 1u << 6;  // FIFO and shift register empty

static bool rtl8710b_tx_empty(int8_t port) {
  const uintptr_t lsr = RTL8710B_UART_BASES[port] + RTL8710B_UART_LSR_OFFSET;
  // NOLINTNEXTLINE(performance-no-int-to-ptr,clang-analyzer-core.FixedAddressDereference) - MMIO register
  return (*reinterpret_cast<volatile uint32_t *>(lsr) & RTL8710B_UART_LSR_TEMT) != 0;
}
#endif

#if defined(USE_UART_LOAD_SETTINGS) && (defined(USE_LN882X) || defined(USE_RTL87XX))
void LibreTinyUARTComponent::keep_supported_framing_() {
  // Put back so a caller such as serial_proxy sees the framing was not applied
#ifdef USE_LN882X
  if (this->get_config() == SERIAL_8N1)
    return;
  this->data_bits_ = 8;
  this->parity_ = UART_CONFIG_PARITY_NONE;
  this->stop_bits_ = 1;
  ESP_LOGW(TAG, "LN882x supports only 8N1; other framing is not applied");
#else
  // The Realtek cores send 5 or 6 data bits as 7 (RTL8710B) or 8 (RTL8720C)
  if (this->data_bits_ >= 7)
    return;
  const uint8_t requested = this->data_bits_;
#ifdef USE_LIBRETINY_VARIANT_RTL8720C
  this->data_bits_ = 8;
#else
  this->data_bits_ = 7;
#endif
  ESP_LOGW(TAG, "%u data bits are not supported; the port uses %u", requested, this->data_bits_);
#endif
}
#endif

#ifdef USE_UART_LOAD_SETTINGS
void LibreTinyUARTComponent::load_settings(bool dump_config) {
#ifdef USE_UART_TX_BREAK
  // A held break has closed the port; releasing it opens the port with the new settings
  if (this->tx_break_) {
#if defined(USE_LN882X) || defined(USE_RTL87XX)
    this->keep_supported_framing_();
#endif
    return;
  }
#endif
  // Only a hardware port this component has started can change its settings: LibreTiny's SoftwareSerial ignores a
  // second begin(), and before or after a failed setup() the port may be the logger's.
  SerialClass *hardware = hardware_serial(this->hardware_idx_);
  if (hardware == nullptr || this->serial_ != hardware || !*hardware) {
    ESP_LOGW(TAG, "Only a started hardware UART can load new settings");
    return;
  }
  // set_baud_rate() can be called with 0 from a lambda; the port keeps its last rate
  if (this->baud_rate_ == 0) {
    ESP_LOGW(TAG, "Baud rate 0 is not valid; settings not changed");
    return;
  }
  // Bytes still to be sent would otherwise go out at the new settings. flush() returns once the FIFO is empty, and
  // on BK72xx it waits for the other port too, so this waits for the FIFO of this port, then one more character.
  // A character is a start bit, up to 8 data bits, parity and 2 stop bits. A port a TX break reopened at rate 0 has
  // nothing to wait for.
  const uint32_t char_us = this->port_baud_rate_ == 0 ? 0 : 12 * 1000000 / this->port_baud_rate_ + 1;
#if defined(USE_BK72XX)
  // The FIFO holds fewer than 256 bytes (8-bit count): if it does not drain by then, the settings stay unchanged
  const uint32_t start = micros();
  while (!uart_is_tx_fifo_empty(this->hardware_idx_ - 1)) {
    if (micros() - start > 256 * char_us) {
      ESP_LOGW(TAG, "TX did not finish; settings not changed");
      return;
    }
  }
  delay_microseconds_safe(char_us);
#elif defined(USE_LIBRETINY_VARIANT_RTL8710B)
  // flush() here gives up after about 1 ms: wait for the transmitter-empty bit (FIFO and shift register) instead,
  // for at most the 16-byte FIFO and the shift register; an idle port does not wait
  const uint32_t start = micros();
  while (!rtl8710b_tx_empty(this->hardware_idx_)) {
    if (micros() - start > 17 * char_us) {
      ESP_LOGW(TAG, "TX did not finish; settings not changed");
      return;
    }
  }
#elif defined(USE_LN882X)
  // flush() returns while two characters are still in the UART (holding and shift register)
  hardware->flush();
  delay_microseconds_safe(2 * char_us);
#else
  hardware->flush();
  delay_microseconds_safe(char_us);
#endif
  this->port_baud_rate_ = this->baud_rate_;
#if defined(USE_LN882X)
  // The LN882x core keeps 8N1. Its configure() zeroes the port while its RX interrupt is live, which a byte arriving
  // then turns into an endless interrupt loop, so only the baud rate is set.
  serial_setbaudrate(serial_handles[this->hardware_idx_], this->baud_rate_);
#elif defined(USE_BK72XX)
  // BK72xx configure() registers the port with the SDK again on every call, growing its device table on the heap;
  // uart_hw_set_change() only rewrites the port's registers, the way configure() ends.
  bk_uart_config_t cfg{};
  cfg.baud_rate = this->baud_rate_;
  cfg.data_width = static_cast<uart_data_width_t>(this->data_bits_ - 5);
  cfg.parity = this->parity_ == UART_CONFIG_PARITY_EVEN  ? BK_PARITY_EVEN
               : this->parity_ == UART_CONFIG_PARITY_ODD ? BK_PARITY_ODD
                                                         : BK_PARITY_NO;
  cfg.stop_bits = this->stop_bits_ == 2 ? BK_STOP_BITS_2 : BK_STOP_BITS_1;
  cfg.flow_control = FLOW_CTRL_DISABLED;
  // LibreTiny's port 1 is the SDK's UART1_PORT (0)
  uart_hw_set_change(this->hardware_idx_ - 1, &cfg);
#else
  // Changes the settings in place, on the pins setup() chose
  hardware->configure(this->baud_rate_, this->get_config());
#ifdef USE_LIBRETINY_VARIANT_RTL8710B
  this->enable_rx_();
#endif
#endif
#if defined(USE_LN882X) || defined(USE_RTL87XX)
  // After the change: the warning could run a log automation that closes the port
  this->keep_supported_framing_();
#endif
  if (dump_config) {
    ESP_LOGCONFIG(TAG, "UART bus was reloaded.");
    this->dump_config();
  }
}
#endif  // USE_UART_LOAD_SETTINGS

}  // namespace esphome::uart
#endif  // USE_LIBRETINY
