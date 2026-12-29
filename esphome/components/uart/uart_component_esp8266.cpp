#ifdef USE_ESP8266
#include "uart_component_esp8266.h"
#include <esp8266_peri.h>
#include <optional>
#include "esphome/core/application.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#ifdef USE_UART_WAKE_LOOP_ON_RX
#include "esphome/core/wake.h"
#endif

#ifdef USE_LOGGER
#include "esphome/components/logger/logger.h"
#endif

namespace esphome::uart {

ESPHOME_LOG_TAG(TAG, "uart");
// Edge decoder up to this baud rate (auto baud validation in __init__.py repeats it); at 38400 WiFi interrupt latency
// corrupts bytes.
static constexpr uint32_t SW_SERIAL_EDGE_MODE_MAX_BAUD = 19200;
// TX locks interrupts per bit up to this baud rate and per byte above it. At 38400 byte locks still trip the Wi-Fi
// watchdog when every byte is below 0x80, while an interrupt between bits leaves the bytes intact; at 115200 it
// stretches bits enough to corrupt them.
static constexpr uint32_t SW_SERIAL_TX_BIT_LOCK_MAX_BAUD = 38400;
// Edge decoder time base: 1/16 us from the 1 MHz system timer, which keeps its rate during a
// CpuFrequencyBoost; the cycle counter does not.
static constexpr uint32_t RX_TICKS_PER_SECOND = 16000000;
// A byte lock lets pending interrupts run right after an edge when the next edge is at least this far away, so their
// delay lands inside a run of equal bits. Locks longer than about 6 bits at 57600 trip the Wi-Fi watchdog.
static constexpr uint32_t TX_UNLOCK_MIN_RUN_CYCLES = F_CPU / 1000000 * 30;
// Longest per-bit TX interrupt lock; 200 us still tripped the Wi-Fi interrupt handler's assert (hardware WDT) at 1200
// baud under load. Must outlast an interrupt that starts just before it (edges were up to 23 us late with no lock).
static constexpr uint32_t MAX_TX_LOCK_CYCLES = F_CPU / 1000000 * 50;
__attribute__((always_inline)) static inline uint32_t rx_now() { return micros() << 4; }
bool ESP8266UartComponent::serial0_in_use = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

bool ESP8266UartComponent::serial0_swapped = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

uint32_t ESP8266UartComponent::get_config() {
  uint32_t config = 0;

  if (this->parity_ == UART_CONFIG_PARITY_NONE) {
    config |= UART_PARITY_NONE;
  } else if (this->parity_ == UART_CONFIG_PARITY_EVEN) {
    config |= UART_PARITY_EVEN;
  } else if (this->parity_ == UART_CONFIG_PARITY_ODD) {
    config |= UART_PARITY_ODD;
  }

  switch (this->data_bits_) {
    case 5:
      config |= UART_NB_BIT_5;
      break;
    case 6:
      config |= UART_NB_BIT_6;
      break;
    case 7:
      config |= UART_NB_BIT_7;
      break;
    case 8:
      config |= UART_NB_BIT_8;
      break;
  }

  if (this->stop_bits_ == 1) {
    config |= UART_NB_STOP_BIT_1;
  } else {
    config |= UART_NB_STOP_BIT_2;
  }

  if (this->tx_pin_ != nullptr && this->tx_pin_->is_inverted())
    config |= BIT(22);
  if (this->rx_pin_ != nullptr && this->rx_pin_->is_inverted())
    config |= BIT(19);

  return config;
}

void ESP8266UartComponent::setup() {
  auto setup_pin_if_needed = [](InternalGPIOPin *pin) {
    if (!pin) {
      return;
    }
    const auto mask = gpio::Flags::FLAG_OPEN_DRAIN | gpio::Flags::FLAG_PULLUP | gpio::Flags::FLAG_PULLDOWN;
    if ((pin->get_flags() & mask) != gpio::Flags::FLAG_NONE) {
      pin->setup();
    }
  };

  setup_pin_if_needed(this->rx_pin_);
  if (this->rx_pin_ != this->tx_pin_) {
    setup_pin_if_needed(this->tx_pin_);
  }

  // Use Arduino HardwareSerial UARTs if all used pins match the ones
  // preconfigured by the platform. For example if RX disabled but TX pin
  // is 1 we still want to use Serial.
  SerialConfig config = static_cast<SerialConfig>(get_config());

#ifdef USE_ESP8266_UART_SERIAL
  if (!ESP8266UartComponent::serial0_in_use && (tx_pin_ == nullptr || tx_pin_->get_pin() == 1) &&
      (rx_pin_ == nullptr || rx_pin_->get_pin() == 3)
#ifdef USE_LOGGER
      // we will use UART0 if logger isn't using it in swapped mode
      && (logger::global_logger->get_hw_serial() == nullptr ||
          logger::global_logger->get_uart() != logger::UART_SELECTION_UART0_SWAP)
#endif
  ) {
    this->hw_serial_ = &Serial;
    this->hw_serial_->begin(this->baud_rate_, config, this->serial_mode_());
    this->hw_serial_->setRxBufferSize(this->rx_buffer_size_);
    ESP8266UartComponent::serial0_in_use = true;
  } else if (!ESP8266UartComponent::serial0_in_use && (tx_pin_ == nullptr || tx_pin_->get_pin() == 15) &&
             (rx_pin_ == nullptr || rx_pin_->get_pin() == 13)
#ifdef USE_LOGGER
             // we will use UART0 swapped if logger isn't using it in regular mode
             && (logger::global_logger->get_hw_serial() == nullptr ||
                 logger::global_logger->get_uart() != logger::UART_SELECTION_UART0)
#endif
  ) {
    this->hw_serial_ = &Serial;
    this->hw_serial_->begin(this->baud_rate_, config, this->serial_mode_());
    this->hw_serial_->setRxBufferSize(this->rx_buffer_size_);
    this->hw_serial_->swap();
    ESP8266UartComponent::serial0_in_use = true;
    ESP8266UartComponent::serial0_swapped = true;
  } else
#endif  // USE_ESP8266_UART_SERIAL
#ifdef USE_ESP8266_UART_SERIAL1
      if ((tx_pin_ == nullptr || tx_pin_->get_pin() == 2) && (rx_pin_ == nullptr || rx_pin_->get_pin() == 8)) {
    this->hw_serial_ = &Serial1;
    this->hw_serial_->begin(this->baud_rate_, config, this->serial_mode_());
    this->hw_serial_->setRxBufferSize(this->rx_buffer_size_);
  } else
#endif  // USE_ESP8266_UART_SERIAL1
  {
    this->sw_serial_ = new ESP8266SoftwareSerial();  // NOLINT
    this->sw_serial_->setup(tx_pin_, rx_pin_, this->baud_rate_, this->stop_bits_, this->data_bits_, this->parity_,
                            this->rx_buffer_size_);
  }
}

SerialMode ESP8266UartComponent::serial_mode_() const {
  if (this->rx_pin_ != nullptr)
    return SERIAL_FULL;
#ifdef USE_LOGGER
  // Shared with the logger, whose console reader (improv_serial) still needs RX
  if (this->hw_serial_ == logger::global_logger->get_hw_serial())
    return SERIAL_FULL;
#endif
  return SERIAL_TX_ONLY;
}

void ESP8266UartComponent::load_settings(bool dump_config) {
  ESP_LOGCONFIG(TAG, "Loading UART bus settings");
  if (this->hw_serial_ != nullptr) {
    SerialConfig config = static_cast<SerialConfig>(get_config());
    this->hw_serial_->begin(this->baud_rate_, config, this->serial_mode_());
    this->hw_serial_->setRxBufferSize(this->rx_buffer_size_);
#ifdef USE_ESP8266_UART_SERIAL
    // begin() puts UART0 back on GPIO1/GPIO3, so swap it again like setup() did for GPIO15/GPIO13
    if (this->hw_serial_ == &Serial && ESP8266UartComponent::serial0_swapped)
      this->hw_serial_->swap();
#endif  // USE_ESP8266_UART_SERIAL
  } else {
    this->sw_serial_->setup(this->tx_pin_, this->rx_pin_, this->baud_rate_, this->stop_bits_, this->data_bits_,
                            this->parity_, this->rx_buffer_size_);
  }
#ifdef USE_UART_TX_BREAK
  // begin() and the software serial setup put TX back to idle
  if (this->tx_break_)
    this->set_tx_break(true);
#endif
  if (dump_config) {
    ESP_LOGCONFIG(TAG, "UART bus was reloaded.");
    this->dump_config();
  }
}

#ifdef USE_UART_TX_BREAK
bool ESP8266UartComponent::set_tx_break(bool enable) {
  if (this->tx_pin_ == nullptr)
    return false;
  this->tx_break_ = enable;
  if (this->hw_serial_ == nullptr) {
    // software serial drives the pin as a GPIO
    this->tx_pin_->digital_write(!enable);
    return true;
  }
  int uart_nr = UART1;
#ifdef USE_ESP8266_UART_SERIAL
  if (this->hw_serial_ == &Serial)
    uart_nr = UART0;
#endif
  if (enable) {
    USC0(uart_nr) |= BIT(UCBRK);
  } else {
    USC0(uart_nr) &= ~BIT(UCBRK);
  }
  return true;
}
#endif

void ESP8266UartComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "UART Bus:");
  LOG_PIN("  TX Pin: ", this->tx_pin_);
  LOG_PIN("  RX Pin: ", this->rx_pin_);
  if (this->rx_pin_ != nullptr) {
    ESP_LOGCONFIG(TAG, "  RX Buffer Size: %u", this->rx_buffer_size_);  // NOLINT
  }
  ESP_LOGCONFIG(TAG,
                "  Baud Rate: %u baud\n"
                "  Data Bits: %u\n"
                "  Parity: %s\n"
                "  Stop bits: %u",
                this->baud_rate_, this->data_bits_, LOG_STR_ARG(parity_to_str(this->parity_)), this->stop_bits_);
  if (this->hw_serial_ != nullptr) {
    ESP_LOGCONFIG(TAG, "  Using hardware serial interface.");
  } else {
    ESP_LOGCONFIG(TAG, "  Using software serial"
#ifdef USE_UART_WAKE_LOOP_ON_RX
                       "\n  Wake on data RX: ENABLED"
#endif
    );
    if (this->rx_pin_ != nullptr) {
      ESP_LOGCONFIG(TAG, "  RX decoder: %s",
                    this->baud_rate_ <= SW_SERIAL_EDGE_MODE_MAX_BAUD ? LOG_STR_LITERAL("edge")
                                                                     : LOG_STR_LITERAL("start bit sampler"));
#ifdef USE_UART_AUTO_BAUD
      if (this->baud_rate_ <= SW_SERIAL_EDGE_MODE_MAX_BAUD) {
        ESP_LOGCONFIG(TAG, "  Auto baud sync byte: 0x%02X", UART_AUTO_BAUD_SYNC_BYTE);
      }
#endif
    }
    if (this->tx_pin_ != nullptr && this->baud_rate_ <= SW_SERIAL_TX_BIT_LOCK_MAX_BAUD &&
        this->sw_serial_->locks_whole_frame()) {
      ESP_LOGW(TAG,
               "  TX locks interrupts for whole bytes because a software UART receives above %u baud; Wi-Fi "
               "watchdog resets are possible under load",
               (unsigned) SW_SERIAL_EDGE_MODE_MAX_BAUD);
    }
  }
  this->check_logger_conflict();
}

void ESP8266UartComponent::check_logger_conflict() {
#ifdef USE_LOGGER
  if (this->hw_serial_ == nullptr || logger::global_logger->get_baud_rate() == 0) {
    return;
  }

  if (this->hw_serial_ == logger::global_logger->get_hw_serial()) {
    ESP_LOGW(TAG, "  You're using the same serial port for logging and the UART component. Please "
                  "disable logging over the serial port by setting logger->baud_rate to 0.");
  }
#endif
}

void ESP8266UartComponent::write_array(const uint8_t *data, size_t len) {
  if (this->hw_serial_ != nullptr) {
    this->hw_serial_->write(data, len);
  } else {
    for (size_t i = 0; i < len; i++)
      this->sw_serial_->write_byte(data[i]);
  }
#ifdef USE_UART_DEBUGGER
  for (size_t i = 0; i < len; i++) {
    this->debug_callback_.call(UART_DIRECTION_TX, data[i]);
  }
#endif
}
bool ESP8266UartComponent::peek_byte(uint8_t *data) {
  if (!this->check_read_timeout_())
    return false;
  *data = this->hw_serial_ != nullptr ? this->hw_serial_->peek() : this->sw_serial_->peek_byte();
  return true;
}
bool ESP8266UartComponent::read_array(uint8_t *data, size_t len) {
  if (!this->check_read_timeout_(len))
    return false;
  if (this->hw_serial_ != nullptr) {
    this->hw_serial_->readBytes(data, len);
  } else {
    for (size_t i = 0; i < len; i++)
      data[i] = this->sw_serial_->read_byte();
  }
#ifdef USE_UART_DEBUGGER
  for (size_t i = 0; i < len; i++) {
    this->debug_callback_.call(UART_DIRECTION_RX, data[i]);
  }
#endif
  return true;
}
size_t ESP8266UartComponent::available() {
  if (this->hw_serial_ != nullptr) {
    return this->hw_serial_->available();
  } else {
    return this->sw_serial_->available();
  }
}
size_t ESP8266UartComponent::available_for_write() {
  if (this->hw_serial_ != nullptr) {
    return this->hw_serial_->availableForWrite();
  }
  return SIZE_MAX;  // software serial bit-bangs each byte synchronously; there is no buffer to fill
}
UARTFlushResult ESP8266UartComponent::flush() {
  ESP_LOGVV(TAG, "    Flushing");
  if (this->hw_serial_ != nullptr) {
    this->hw_serial_->flush();
  } else {
    this->sw_serial_->flush();
  }
  return UARTFlushResult::UART_FLUSH_RESULT_ASSUMED_SUCCESS;
}
void ESP8266SoftwareSerial::setup(InternalGPIOPin *tx_pin, InternalGPIOPin *rx_pin, uint32_t baud_rate,
                                  uint8_t stop_bits, uint32_t data_bits, UARTParityOptions parity,
                                  size_t rx_buffer_size) {
  // load_settings() re-enters here
  if (this->gpio_rx_pin_ != nullptr)
    this->gpio_rx_pin_->detach_interrupt();
  // This instance counted itself if its RX ran the whole-byte interrupt
  if (this->blocking_rx_ && this->gpio_rx_pin_ != nullptr)
    blocking_rx_count--;
  // RX disabled: forget the old pin, so a later reload does not remove this instance from the count again
  if (rx_pin == nullptr)
    this->gpio_rx_pin_ = nullptr;
  this->bit_time_ = F_CPU / baud_rate;
  this->stop_bits_ = stop_bits;
  this->data_bits_ = data_bits;
  this->parity_ = parity;
  const bool edge_mode = baud_rate <= SW_SERIAL_EDGE_MODE_MAX_BAUD;
  this->blocking_rx_ = !edge_mode;
  this->lock_frame_ = baud_rate > SW_SERIAL_TX_BIT_LOCK_MAX_BAUD;
  // to_isr() allocates, so call it only for a new or changed pin
  if (tx_pin != nullptr) {
    if (tx_pin != this->gpio_tx_pin_)
      this->tx_pin_ = tx_pin->to_isr();
    gpio_tx_pin_ = tx_pin;
    gpio_tx_pin_->setup();
    tx_pin_.digital_write(true);
  }
  if (rx_pin != nullptr) {
    if (rx_pin != this->gpio_rx_pin_)
      this->rx_pin_ = rx_pin->to_isr();
    gpio_rx_pin_ = rx_pin;
    gpio_rx_pin_->setup();
    uint8_t *buffer = this->rx_.buffer();
    if (this->rx_.buffer_size() != rx_buffer_size) {
      delete[] buffer;                       // NOLINT
      buffer = new uint8_t[rx_buffer_size];  // NOLINT
    }
    this->rx_.setup((RX_TICKS_PER_SECOND + baud_rate / 2) / baud_rate, data_bits, parity != UART_CONFIG_PARITY_NONE,
                    stop_bits, buffer, rx_buffer_size);
    this->rx_.reset(rx_now(), this->rx_pin_.digital_read());
    if (edge_mode) {
      gpio_rx_pin_->attach_interrupt(ESP8266SoftwareSerial::gpio_intr_edge, this, gpio::INTERRUPT_ANY_EDGE);
    } else {
      gpio_rx_pin_->attach_interrupt(ESP8266SoftwareSerial::gpio_intr, this, gpio::INTERRUPT_FALLING_EDGE);
      blocking_rx_count++;
    }
  }
}
// A byte can arrive while a CpuFrequencyBoost has an 80 MHz build at 160 MHz; the clock select bit doubles
// the bit time then. The whole byte is read inside the ISR, so the clock cannot change partway through.
__attribute__((always_inline)) static inline uint32_t rx_bit_time(uint32_t bit_time) {
#if F_CPU != 160000000L
  // NOLINTNEXTLINE(clang-analyzer-core.FixedAddressDereference) -- CPU2X is MMIO at a fixed address
  return bit_time << (CPU2X & 1);
#else
  return bit_time;
#endif
}

void IRAM_ATTR ESP8266SoftwareSerial::gpio_intr(ESP8266SoftwareSerial *arg) {
  const uint32_t bit_time = rx_bit_time(arg->bit_time_);
  uint32_t wait = bit_time + bit_time / 3 - 500;
  const uint32_t start = arch_get_cpu_cycle_count();
  uint8_t rec = 0;
  // Manually unroll the loop
  for (int i = 0; i < arg->data_bits_; i++)
    rec |= arg->read_bit_(&wait, start, bit_time) << i;

  /* If parity is enabled, just read it and ignore it. */
  /* TODO: Should we check parity? Or is it too slow for nothing added..*/
  if (arg->parity_ == UART_CONFIG_PARITY_EVEN || arg->parity_ == UART_CONFIG_PARITY_ODD)
    arg->read_bit_(&wait, start, bit_time);

  // Stop bit
  arg->wait_(&wait, start, bit_time);
  if (arg->stop_bits_ == 2)
    arg->wait_(&wait, start, bit_time);

  arg->rx_.push_byte(rec);
  // Clear RX pin so that the interrupt doesn't re-trigger right away again.
  arg->rx_pin_.clear_interrupt();
#ifdef USE_UART_WAKE_LOOP_ON_RX
  // Wake the main loop so the consuming component drains the byte promptly
  // instead of waiting for the next loop_interval_ tick. Important for timing
  // sensitive setups that poll read() in a tight loop (e.g. fingerprint_grow).
  wake_loop_isrsafe();
#endif
}
void IRAM_ATTR ESP8266SoftwareSerial::gpio_intr_edge(ESP8266SoftwareSerial *arg) {
  const uint32_t now = rx_now();
  const bool level = arg->rx_pin_.digital_read();
  [[maybe_unused]] const bool wake = arg->rx_.on_edge(now, level);
#ifdef USE_UART_WAKE_LOOP_ON_RX
  if (wake)
    wake_loop_isrsafe();
#endif
}
void ESP8266SoftwareSerial::rx_finalize_pending_() {
  if (!this->rx_.finalize_due(rx_now())) {
#ifdef USE_UART_WAKE_LOOP_ON_RX
    // Tail not elapsed; wake again only once drained
    if (this->rx_.available() == 0)
      wake_loop_threadsafe();
#endif
    return;
  }
  InterruptLock lock;
  this->rx_.finalize(rx_now());
}
void IRAM_ATTR HOT ESP8266SoftwareSerial::write_byte(uint8_t data) {
  if (this->gpio_tx_pin_ == nullptr) {
    ESP_LOGE(TAG, "UART doesn't have TX pins set!");
    return;
  }
  bool parity_bit = false;
  bool need_parity_bit = true;
  if (this->parity_ == UART_CONFIG_PARITY_EVEN) {
    parity_bit = false;
  } else if (this->parity_ == UART_CONFIG_PARITY_ODD) {
    parity_bit = true;
  } else {
    need_parity_bit = false;
  }

  // Transmit runs from the main loop and never overlaps a CpuFrequencyBoost
  const uint32_t bit_time = this->bit_time_;
  // Data bits LSB first, then the parity bit
  uint32_t frame = data & ((1u << this->data_bits_) - 1);
  uint32_t num_bits = this->data_bits_;
  if (need_parity_bit) {
    parity_bit ^= __builtin_parity(frame);
    frame |= uint32_t(parity_bit) << num_bits++;
  }
  // Decided before the start bit so the timed loop only tests a bit
  const SoftwareSerialTxFrame tx = software_serial_tx_frame(frame, num_bits, bit_time, TX_UNLOCK_MIN_RUN_CYCLES,
                                                            this->lock_frame_ && blocking_rx_count == 0);
  const uint32_t line = tx.line;
  const uint32_t high_from = tx.high_from;
  const uint32_t unlock_at = tx.unlock_at;
  std::optional<InterruptLock> frame_lock;
  if (this->locks_whole_frame())
    frame_lock.emplace();
  uint32_t start;
  {
    InterruptLock lock;
    // Start bit
    this->tx_pin_.digital_write(false);
    start = arch_get_cpu_cycle_count();
  }
  uint32_t wait = bit_time;
  for (uint32_t pos = 0; pos <= high_from; pos++) {
    if (pos != 0)
      this->write_bit_((line >> pos) & 1, &wait, start, bit_time);
    if ((unlock_at >> pos) & 1)
      frame_lock.emplace();  // drops the held lock first, so pending interrupts run
  }
  this->write_bit_(true, &wait, start, bit_time);
  // Hold that high run with interrupts on: one that runs past it only delays the next start bit, and back-to-back
  // byte locks with no gap between them trip the Wi-Fi watchdog
  frame_lock.reset();
  for (uint32_t i = high_from; i < num_bits + this->stop_bits_; i++)
    this->wait_(&wait, start, bit_time);
}
void IRAM_ATTR ESP8266SoftwareSerial::wait_(uint32_t *wait, const uint32_t &start, uint32_t bit_time) {
  while (arch_get_cpu_cycle_count() - start < *wait)
    ;
  *wait += bit_time;
}
bool IRAM_ATTR ESP8266SoftwareSerial::read_bit_(uint32_t *wait, const uint32_t &start, uint32_t bit_time) {
  this->wait_(wait, start, bit_time);
  return this->rx_pin_.digital_read();
}
// Locks only from MAX_TX_LOCK_CYCLES before the edge to the edge, so a pending interrupt runs right after it; a bit
// longer than that (up to 19200 baud) spins with interrupts on first. Nests inside a frame lock.
void IRAM_ATTR ESP8266SoftwareSerial::write_bit_(bool bit, uint32_t *wait, const uint32_t &start, uint32_t bit_time) {
  while (arch_get_cpu_cycle_count() - start + MAX_TX_LOCK_CYCLES < *wait)
    ;
  InterruptLock lock;
  this->wait_(wait, start, bit_time);
  this->tx_pin_.digital_write(bit);
}
uint8_t ESP8266SoftwareSerial::read_byte() {
  this->rx_sync_();
  return this->rx_.read_byte();
}
uint8_t ESP8266SoftwareSerial::peek_byte() {
  this->rx_sync_();
  return this->rx_.peek_byte();
}
void ESP8266SoftwareSerial::flush() {
  // Flush is a NO-OP with software serial, all bytes are written immediately.
}
size_t ESP8266SoftwareSerial::available() {
  this->rx_sync_();
  return this->rx_.available();
}

}  // namespace esphome::uart
#endif  // USE_ESP8266
