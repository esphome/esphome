#pragma once
#include "esphome/core/application.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include <algorithm>
#include <utility>
#include <vector>

#ifdef USE_ESP32

#include "driver/spi_master.h"

using SPIInterface = spi_host_device_t;

#elif defined(USE_ARDUINO) && !defined(USE_LIBRETINY)

#include <SPI.h>

#ifdef USE_RP2
using SPIInterface = SPIClassRP2040 *;
#else
using SPIInterface = SPIClass *;
#endif

#elif defined(USE_ZEPHYR)

struct device;
using SPIInterface = const device *;

#elif defined(USE_HOST) || defined(CLANG_TIDY)

using SPIInterface = void *;  // Stub for platforms without SPI (e.g., host)

#endif  // USE_ESP32 / USE_ARDUINO

/**
 * Implementation of SPI Controller mode.
 */
namespace esphome::spi {

#define LOG_SPI_DEVICE(this) ESP_LOGCONFIG(TAG, "  CS Pin: %d", esphome::spi::Utility::get_pin_no(this->cs_));

/// The bit-order for SPI devices. This defines how the data read from and written to the device is interpreted.
enum SPIBitOrder {
  /// The least significant bit is transmitted/received first.
  BIT_ORDER_LSB_FIRST,
  /// The most significant bit is transmitted/received first.
  BIT_ORDER_MSB_FIRST,
};
/** The SPI clock signal polarity,
 *
 * This defines how the clock signal is used. Flipping this effectively inverts the clock signal.
 */
enum SPIClockPolarity {
  /** The clock signal idles on LOW. (CPOL=0)
   *
   * A rising edge means a leading edge for the clock.
   */
  CLOCK_POLARITY_LOW = false,
  /** The clock signal idles on HIGH. (CPOL=1)
   *
   * A falling edge means a trailing edge for the clock.
   */
  CLOCK_POLARITY_HIGH = true,
};
/** The SPI clock signal phase.
 *
 * This defines when the data signals are sampled. Most SPI devices use the LEADING clock phase.
 */
enum SPIClockPhase {
  /// The data is sampled on a leading clock edge. (CPHA=0)
  CLOCK_PHASE_LEADING,
  /// The data is sampled on a trailing clock edge. (CPHA=1)
  CLOCK_PHASE_TRAILING,
};

/**
 * Modes mapping to clock phase and polarity.
 *
 */

enum SPIMode {
  MODE0 = 0,
  MODE1 = 1,
  MODE2 = 2,
  MODE3 = 3,
};
/** The SPI clock signal frequency, which determines the transfer bit rate/second.
 *
 * Implementations can use the pre-defined constants here, or use an integer in the template definition
 * to manually use a specific data rate.
 */
enum SPIDataRate : uint32_t {
  DATA_RATE_1KHZ = 1000,
  DATA_RATE_75KHZ = 75000,
  DATA_RATE_200KHZ = 200000,
  DATA_RATE_1MHZ = 1000000,
  DATA_RATE_2MHZ = 2000000,
  DATA_RATE_4MHZ = 4000000,
  DATA_RATE_5MHZ = 5000000,
  DATA_RATE_8MHZ = 8000000,
  DATA_RATE_10MHZ = 10000000,
  DATA_RATE_20MHZ = 20000000,
  DATA_RATE_40MHZ = 40000000,
  DATA_RATE_80MHZ = 80000000,
};

/**
 * A pin to replace those that don't exist.
 */
class NullPin : public GPIOPin {
  friend class SPIComponent;

  friend class SPIDelegate;

  friend class SPIDelegateThreeWire;

  friend class Utility;

 public:
  void setup() override {}

  void pin_mode(gpio::Flags flags) override {}

  gpio::Flags get_flags() const override { return gpio::Flags::FLAG_NONE; }

  bool digital_read() override { return false; }

  void digital_write(bool value) override {}

  size_t dump_summary(char *buffer, size_t len) const override {
    if (len > 0)
      buffer[0] = '\0';
    return 0;
  }

 protected:
  static NullPin instance;         // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
  static GPIOPin *const NULL_PIN;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
  // https://bugs.llvm.org/show_bug.cgi?id=48040
};

// Constant-initialized, so both are valid before any dynamic initialization runs.
inline constinit NullPin NullPin::instance;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
inline GPIOPin *const NullPin::NULL_PIN = &NullPin::instance;

class Utility {
 public:
  static int get_pin_no(GPIOPin *pin) {
    if (pin == nullptr || !pin->is_internal())
      return -1;
    if (((InternalGPIOPin *) pin)->is_inverted())
      return -1;
    return ((InternalGPIOPin *) pin)->get_pin();
  }

  static SPIMode get_mode(SPIClockPolarity polarity, SPIClockPhase phase) {
    if (polarity == CLOCK_POLARITY_HIGH) {
      return phase == CLOCK_PHASE_LEADING ? MODE2 : MODE3;
    }
    return phase == CLOCK_PHASE_LEADING ? MODE0 : MODE1;
  }

  static SPIClockPhase get_phase(SPIMode mode) {
    switch (mode) {
      case MODE0:
      case MODE2:
        return CLOCK_PHASE_LEADING;
      default:
        return CLOCK_PHASE_TRAILING;
    }
  }

  static SPIClockPolarity get_polarity(SPIMode mode) {
    switch (mode) {
      case MODE0:
      case MODE1:
        return CLOCK_POLARITY_LOW;
      default:
        return CLOCK_POLARITY_HIGH;
    }
  }
};

class SPIDelegateDummy;

#ifdef USE_SPI_RX_DELAY
// A device with no rx_delay keeps the delay of its interface
static constexpr uint8_t RX_DELAY_UNSET = 0xFF;
#endif

// represents a device attached to an SPI bus, with a defined clock rate, mode and bit order. On Arduino this is
// a thin wrapper over SPIClass.
class SPIDelegate {
  friend class SPIClient;
  friend class SPIComponent;  // hands out NULL_DELEGATE for a failed bus

 public:
  SPIDelegate() = default;

  SPIDelegate(uint32_t data_rate, SPIBitOrder bit_order, SPIMode mode, GPIOPin *cs_pin)
      : bit_order_(bit_order), data_rate_(data_rate), mode_(mode), cs_pin_(cs_pin) {
    if (this->cs_pin_ == nullptr)
      this->cs_pin_ = NullPin::NULL_PIN;
    setup_output_pin(this->cs_pin_, true);
  }

  virtual ~SPIDelegate() {};

  // enable CS if configured.
  virtual void begin_transaction() { this->cs_pin_->digital_write(false); }

  // end the transaction
  virtual void end_transaction() { this->cs_pin_->digital_write(true); }

  // transfer one byte, return the byte that was read.
  virtual uint8_t transfer(uint8_t data) = 0;

  // transfer a buffer, replace the contents with read data
  virtual void transfer(uint8_t *ptr, size_t length) { this->transfer(ptr, ptr, length); }

  virtual void transfer(const uint8_t *txbuf, uint8_t *rxbuf, size_t length) {
    for (size_t i = 0; i != length; i++)
      rxbuf[i] = this->transfer(txbuf[i]);
  }

  /**
   * write a variable length data item, up to 16 bits.
   * @param data The data to send. Should be LSB-aligned (i.e. top bits will be discarded.)
   * @param num_bits The number of bits to send
   */
  virtual void write(uint16_t data, size_t num_bits) {
    esph_log_e("spi_device", "variable length write not implemented");
  }

  virtual void write_cmd_addr_data(size_t cmd_bits, uint32_t cmd, size_t addr_bits, uint32_t address,
                                   const uint8_t *data, size_t length, uint8_t bus_width) {
    esph_log_e("spi_device", "write_cmd_addr_data not implemented");
  }
  // write 16 bits
  virtual void write16(uint16_t data) {
    if (this->bit_order_ == BIT_ORDER_MSB_FIRST) {
      uint16_t buffer = byteswap(data);
      this->write_array(reinterpret_cast<const uint8_t *>(&buffer), 2);
    } else {
      this->write_array(reinterpret_cast<const uint8_t *>(&data), 2);
    }
  }

  virtual void write_array16(const uint16_t *data, size_t length) {
    for (size_t i = 0; i != length; i++) {
      this->write16(data[i]);
    }
  }

  // write the contents of a buffer, ignore read data (buffer is unchanged.)
  virtual void write_array(const uint8_t *ptr, size_t length) {
    for (size_t i = 0; i != length; i++)
      this->transfer(ptr[i]);
  }

  // read into a buffer, write nulls
  virtual void read_array(uint8_t *ptr, size_t length) {
    for (size_t i = 0; i != length; i++)
      ptr[i] = this->transfer(0);
  }

  // check if device is ready
  virtual bool is_ready();

#ifdef USE_SPI_PSRAM_DMA
  void set_psram_dma(bool enable) { this->psram_dma_ = enable; }
#endif
#ifdef USE_SPI_RX_DELAY
  void set_rx_delay(uint8_t rx_delay) { this->rx_delay_ = rx_delay; }
#endif

 protected:
  SPIBitOrder bit_order_{BIT_ORDER_MSB_FIRST};
  uint32_t data_rate_{1000000};
  SPIMode mode_{MODE0};
  GPIOPin *cs_pin_{&NullPin::instance};  // the address is constant, unlike NULL_PIN's value
#ifdef USE_SPI_PSRAM_DMA
  bool psram_dma_{false};
#endif
#ifdef USE_SPI_RX_DELAY
  uint8_t rx_delay_{RX_DELAY_UNSET};
#endif
  static SPIDelegate *const NULL_DELEGATE;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
};

/**
 * A dummy SPIDelegate that complains if it's used.
 */

class SPIDelegateDummy : public SPIDelegate {
 public:
  SPIDelegateDummy() = default;

  uint8_t transfer(uint8_t data) override { return 0; }
  void end_transaction() override {};
  bool is_ready() override { return false; }

  void begin_transaction() override;
};

#ifdef USE_SPI_SOFTWARE
/// An implementation of SPI that relies only on software toggling of pins.
class SPIDelegateBitBash : public SPIDelegate {
 public:
  SPIDelegateBitBash(uint32_t clock, SPIBitOrder bit_order, SPIMode mode, GPIOPin *cs_pin, GPIOPin *clk_pin,
                     GPIOPin *sdo_pin, GPIOPin *sdi_pin)
      : SPIDelegate(clock, bit_order, mode, cs_pin), clk_pin_(clk_pin), sdo_pin_(sdo_pin), sdi_pin_(sdi_pin) {
    // this calculation is pretty meaningless except at very low bit rates.
    this->wait_cycle_ = uint32_t(arch_get_cpu_freq_hz()) / this->data_rate_ / 2ULL;
    this->clock_polarity_ = Utility::get_polarity(this->mode_);
    this->clock_phase_ = Utility::get_phase(this->mode_);
  }

  void begin_transaction() override;

  uint8_t transfer(uint8_t data) override;

  void write(uint16_t data, size_t num_bits) override;

  void write16(uint16_t data) override { this->write(data, 16); };

 protected:
  GPIOPin *clk_pin_;
  GPIOPin *sdo_pin_;
  GPIOPin *sdi_pin_;
  uint32_t last_transition_{0};
  uint32_t wait_cycle_;
  SPIClockPolarity clock_polarity_;
  SPIClockPhase clock_phase_;

  void HOT cycle_clock_() {
    while (arch_get_cpu_cycle_count() - this->last_transition_ < this->wait_cycle_)
      continue;
  }
  void HOT set_clock_(bool level) {
    this->clk_pin_->digital_write(level);
    this->last_transition_ = arch_get_cpu_cycle_count();  // After the write, as an interrupt can delay it
  }
  /// With sampling on the leading edge: sends a bit and clocks it in, up to the trailing edge, which the caller
  /// makes. Returns the bit read before the leading edge.
  bool HOT leading_bit_(bool bit) {
    this->sdo_pin_->digital_write(bit);
    this->cycle_clock_();
    const bool read = this->sdi_pin_->digital_read();
    this->set_clock_(!this->clock_polarity_);
    this->cycle_clock_();
    return read;
  }
  uint16_t transfer_(uint16_t data, size_t num_bits);
};
#endif  // USE_SPI_SOFTWARE

class SPIClient;

class SPIComponent final : public Component {
 public:
  SPIDelegate *register_device(SPIClient *device, SPIMode mode, SPIBitOrder bit_order, uint32_t data_rate,
                               GPIOPin *cs_pin, bool release_device, bool write_only);
  void unregister_device(SPIClient *device);

  void set_clk(GPIOPin *clk) { this->clk_pin_ = clk; }

  void set_miso(GPIOPin *sdi) { this->sdi_pin_ = sdi; }

  void set_mosi(GPIOPin *sdo) { this->sdo_pin_ = sdo; }
  void set_data_pins(std::vector<uint8_t> pins) { this->data_pins_ = std::move(pins); }

  void set_interface(SPIInterface interface) {
    this->interface_ = interface;
    this->using_hw_ = true;
  }

  SPIInterface get_interface() const { return this->interface_; }

  void set_interface_name(const char *name) { this->interface_name_ = name; }

  float get_setup_priority() const override { return setup_priority::BUS; }

  void setup() override;
  void dump_config() override;
  size_t get_bus_width() const {
    if (this->data_pins_.empty()) {
      return 1;
    }
    return this->data_pins_.size();
  }

 protected:
  GPIOPin *clk_pin_{nullptr};
  GPIOPin *sdi_pin_{nullptr};
  GPIOPin *sdo_pin_{nullptr};
  std::vector<uint8_t> data_pins_{};

  SPIInterface interface_{};
  bool using_hw_{false};
  const char *interface_name_{nullptr};
#ifdef USE_ZEPHYR
  friend class ZephyrSPIDelegate;
  // Delegate whose mode and frequency the driver last applied
  const SPIDelegate *active_delegate_{nullptr};
#endif

  // Platform hardware bus: initialise it once, and create a delegate for a device on it
  bool setup_hw_bus_();
  SPIDelegate *new_hw_delegate_(uint32_t data_rate, SPIBitOrder bit_order, SPIMode mode, GPIOPin *cs_pin,
                                bool release_device, bool write_only);
};

using QuadSPIComponent = SPIComponent;
using OctalSPIComponent = SPIComponent;
/**
 * Base class for SPIDevice, un-templated.
 */
class SPIClient {
  friend class SPIComponent;

 public:
  SPIClient(SPIBitOrder bit_order, SPIMode mode, uint32_t data_rate)
      : bit_order_(bit_order), mode_(mode), data_rate_(data_rate) {}

  virtual void spi_setup() {
    esph_log_d("spi_device", "mode %u, data_rate %ukHz", (unsigned) this->mode_, (unsigned) (this->data_rate_ / 1000));
    this->delegate_ = this->parent_->register_device(this, this->mode_, this->bit_order_, this->data_rate_, this->cs_,
                                                     this->release_device_, this->write_only_);
#ifdef USE_SPI_PSRAM_DMA
    this->delegate_->set_psram_dma(this->psram_dma_);
    if (this->psram_dma_) {
      esph_log_config("spi_device", "PSRAM DMA: enabled");
    }
#endif
#ifdef USE_SPI_RX_DELAY
    this->delegate_->set_rx_delay(this->rx_delay_);
#endif
  }

  virtual void spi_teardown() { this->parent_->unregister_device(this); }

  bool spi_is_ready() { return this->delegate_->is_ready(); }
  void set_release_device(bool release) { this->release_device_ = release; }
  void set_write_only(bool write_only) { this->write_only_ = write_only; }
#ifdef USE_SPI_THREE_WIRE
  /// The device answers on the MOSI line, so it cannot send and receive at once: transfer_array() logs an error, and
  /// transfer_byte() only receives.
  void set_three_wire(bool three_wire) { this->three_wire_ = three_wire; }
#endif
#ifdef USE_SPI_PSRAM_DMA
  void set_psram_dma(bool enable) { this->psram_dma_ = enable; }
#endif
#ifdef USE_SPI_RX_DELAY
  void set_rx_delay(uint8_t rx_delay) { this->rx_delay_ = rx_delay; }
#endif

 protected:
  SPIBitOrder bit_order_{BIT_ORDER_MSB_FIRST};
  SPIMode mode_{MODE0};
  uint32_t data_rate_{1000000};
  SPIComponent *parent_{nullptr};
  GPIOPin *cs_{nullptr};
  bool release_device_{false};
  bool write_only_{false};
#ifdef USE_SPI_THREE_WIRE
  bool three_wire_{false};
#endif
#ifdef USE_SPI_PSRAM_DMA
  bool psram_dma_{false};
#endif
#ifdef USE_SPI_RX_DELAY
  uint8_t rx_delay_{RX_DELAY_UNSET};
#endif
  SPIDelegate *delegate_{SPIDelegate::NULL_DELEGATE};
};

/**
 * The SPIDevice is what components using the SPI will create.
 *
 * @tparam BIT_ORDER
 * @tparam CLOCK_POLARITY
 * @tparam CLOCK_PHASE
 * @tparam DATA_RATE
 */
template<SPIBitOrder BIT_ORDER, SPIClockPolarity CLOCK_POLARITY, SPIClockPhase CLOCK_PHASE, SPIDataRate DATA_RATE>
class SPIDevice : public SPIClient {
 public:
  SPIDevice() : SPIClient(BIT_ORDER, Utility::get_mode(CLOCK_POLARITY, CLOCK_PHASE), DATA_RATE) {}

  SPIDevice(SPIComponent *parent, GPIOPin *cs_pin) {
    this->set_spi_parent(parent);
    this->set_cs_pin(cs_pin);
  }

  void spi_setup() override { SPIClient::spi_setup(); }

  void spi_teardown() override { SPIClient::spi_teardown(); }

  void set_spi_parent(SPIComponent *parent) { this->parent_ = parent; }

  void set_cs_pin(GPIOPin *cs) { this->cs_ = cs; }

  void set_data_rate(uint32_t data_rate) { this->data_rate_ = data_rate; }

  void set_bit_order(SPIBitOrder order) { this->bit_order_ = order; }

  void set_mode(SPIMode mode) { this->mode_ = mode; }

  uint8_t read_byte() { return this->delegate_->transfer(0); }

  void read_array(uint8_t *data, size_t length) { this->delegate_->read_array(data, length); }

  /**
   * Write a single data item, up to 32 bits.
   * @param data    The data
   * @param num_bits The number of bits to write. The lower num_bits of data will be sent.
   */
  void write(uint16_t data, size_t num_bits) { this->delegate_->write(data, num_bits); };

  /* Write command, address and data. Command and address will be written as single-bit SPI,
   * data phase can be multiple bit (currently only 1 or 4)
   * @param cmd_bits Number of bits to write in the command phase
   * @param cmd The command value to write
   * @param addr_bits Number of bits to write in addr phase
   * @param address Address data
   * @param data Plain data bytes
   * @param length Number of data bytes
   * @param bus_width The number of data lines to use for the data phase.
   */
  void write_cmd_addr_data(size_t cmd_bits, uint32_t cmd, size_t addr_bits, uint32_t address, const uint8_t *data,
                           size_t length, uint8_t bus_width = 1) {
    this->delegate_->write_cmd_addr_data(cmd_bits, cmd, addr_bits, address, data, length, bus_width);
  }

  void write_byte(uint8_t data) { this->delegate_->write_array(&data, 1); }

  /**
   * Write the array data, replace with received data.
   * @param data
   * @param length
   */
  void transfer_array(uint8_t *data, size_t length) { this->delegate_->transfer(data, length); }

  uint8_t transfer_byte(uint8_t data) { return this->delegate_->transfer(data); }

  /** Write 16 bit data. The driver will byte-swap if required.
   */
  void write_byte16(uint16_t data) { this->delegate_->write16(data); }

  /**
   * Write an array of data as 16 bit values, byte-swapping if required. Use of this should be avoided as
   * it is horribly slow.
   * @param data
   * @param length
   */
  void write_array16(const uint16_t *data, size_t length) { this->delegate_->write_array16(data, length); }

  void enable() { this->delegate_->begin_transaction(); }

  void disable() { this->delegate_->end_transaction(); }

  void write_array(const uint8_t *data, size_t length) { this->delegate_->write_array(data, length); }

  template<size_t N> void write_array(const std::array<uint8_t, N> &data) { this->write_array(data.data(), N); }

  void write_array(const std::vector<uint8_t> &data) { this->write_array(data.data(), data.size()); }

  template<size_t N> void transfer_array(std::array<uint8_t, N> &data) { this->transfer_array(data.data(), N); }

  /// Register access in one chip-select window. The header (an address byte, or a command and address such as
  /// `{INSTRUCTION_READ, reg}`) is sent as given, so the caller adds the chip's read or write flag (`reg | 0x80`).
  template<size_t N> uint8_t read_register(const uint8_t (&header)[N]) {
#ifdef USE_SPI_THREE_WIRE
    if (this->three_wire_) {
      uint8_t value = 0;
      this->read_registers(header, &value, 1);
      return value;
    }
#endif
    // Not `buf[N + 1]{}`: GCC copies the zeros from .rodata, which is RAM on ESP8266
    uint8_t buf[N + 1];
    std::copy_n(header, N, buf);
    buf[N] = 0;
    this->enable();
    this->transfer_array(buf, N + 1);
    this->disable();
    return buf[N];
  }
  uint8_t read_register(uint8_t address) {
    const uint8_t header[]{address};
    return this->read_register(header);
  }

  template<size_t N> void read_registers(const uint8_t (&header)[N], uint8_t *data, size_t length) {
    this->enable();
    this->write_array(header, N);
    this->read_array(data, length);
    this->disable();
  }
  void read_registers(uint8_t address, uint8_t *data, size_t length) {
    const uint8_t header[]{address};
    this->read_registers(header, data, length);
  }

  template<size_t N> void write_register(const uint8_t (&header)[N], uint8_t value) {
    uint8_t buf[N + 1];
    std::copy_n(header, N, buf);
    buf[N] = value;
    this->enable();
    this->write_array(buf, N + 1);
    this->disable();
  }
  void write_register(uint8_t address, uint8_t value) {
    const uint8_t header[]{address};
    this->write_register(header, value);
  }

  /// Burst write, unlike I2C's table form: chips that auto-increment store the bytes in consecutive registers.
  template<size_t N> void write_registers(const uint8_t (&header)[N], const uint8_t *data, size_t length) {
    this->enable();
    this->write_array(header, N);
    this->write_array(data, length);
    this->disable();
  }
  void write_registers(uint8_t address, const uint8_t *data, size_t length) {
    const uint8_t header[]{address};
    this->write_registers(header, data, length);
  }
};

}  // namespace esphome::spi
