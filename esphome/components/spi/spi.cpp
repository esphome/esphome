#include "spi.h"
#include "esphome/core/log.h"
#include "esphome/core/application.h"

#include <cstring>

namespace esphome::spi {

ESPHOME_LOG_TAG(TAG, "spi");

static constinit SPIDelegateDummy null_delegate;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
SPIDelegate *const SPIDelegate::NULL_DELEGATE = &null_delegate;

bool SPIDelegate::is_ready() { return true; }

#ifdef USE_SPI_SOFTWARE
#ifdef USE_SPI_THREE_WIRE
/// For a device that answers on the MOSI line. The line is only driven to write and between transactions, as the
/// device can answer at any other time.
class SPIDelegateThreeWire final : public SPIDelegateBitBash {
 public:
  using SPIDelegateBitBash::SPIDelegateBitBash;
  using SPIDelegateBitBash::transfer;

  void begin_transaction() override {
    this->release_line_();
    SPIDelegateBitBash::begin_transaction();
  }

  void end_transaction() override {
    SPIDelegate::end_transaction();
    this->drive_line_();
  }

  void transfer(const uint8_t *txbuf, uint8_t *rxbuf, size_t length) override {
    ESP_LOGE(TAG, "A three-wire device cannot send and receive at once");
    memset(rxbuf, 0, length);  // The buffer can be the one that was to be sent, which would look like an answer
  }

  void write_array(const uint8_t *ptr, size_t length) override {
    for (size_t i = 0; i != length; i++)
      this->write(ptr[i], 8);
  }

  void write(uint16_t data, size_t num_bits) override {
    if (num_bits == 0)
      return;  // The device may be answering
    this->drive_line_();
    if (this->clock_phase_ == CLOCK_PHASE_TRAILING) {
      this->transfer_(data, num_bits);
      this->release_line_();
      return;
    }
    // The device can answer from the last edge on, so the last bit is sent here, to release the line before that edge
    const bool msb_first = this->bit_order_ == BIT_ORDER_MSB_FIRST;
    this->transfer_(msb_first ? data >> 1 : data, num_bits - 1);
    this->sdo_pin_->digital_write(data & (1 << (msb_first ? 0 : num_bits - 1)));
    this->cycle_clock_();
    this->clk_pin_->digital_write(!this->clock_polarity_);
    this->cycle_clock_();
    this->release_line_();
    this->clk_pin_->digital_write(this->clock_polarity_);
  }

 protected:
  // Both pins are the same. A read also writes zeros, which would drive an input with a pull-up on an RP2, so they go
  // nowhere while the line is released.
  void drive_line_() {
    this->sdo_pin_ = this->sdi_pin_;
    this->sdo_pin_->pin_mode(this->sdo_pin_->get_flags());
  }
  void release_line_() {
    this->sdo_pin_ = NullPin::NULL_PIN;
    this->sdi_pin_->pin_mode(gpio::FLAG_INPUT |
                             (this->sdi_pin_->get_flags() & (gpio::FLAG_PULLUP | gpio::FLAG_PULLDOWN)));
  }
};
#endif  // USE_SPI_THREE_WIRE
#endif  // USE_SPI_SOFTWARE

SPIDelegate *SPIComponent::register_device(SPIClient *device, SPIMode mode, SPIBitOrder bit_order, uint32_t data_rate,
                                           GPIOPin *cs_pin, bool release_device, bool write_only) {
  if (device->delegate_ != SPIDelegate::NULL_DELEGATE) {
    ESP_LOGE(TAG, "Device already registered");
    return device->delegate_;
  }
  if (!this->is_ready()) {
    return SPIDelegate::NULL_DELEGATE;  // the bus failed in setup(); the device stays not ready
  }
#ifdef USE_SPI_SOFTWARE
  if (!this->using_hw_) {
#ifdef USE_SPI_THREE_WIRE
    if (device->three_wire_) {
      return new SPIDelegateThreeWire(data_rate, bit_order, mode, cs_pin, this->clk_pin_, this->sdo_pin_,  // NOLINT
                                      this->sdo_pin_);
    }
#endif
    return new SPIDelegateBitBash(data_rate, bit_order, mode, cs_pin, this->clk_pin_, this->sdo_pin_,  // NOLINT
                                  this->sdi_pin_);
  }
#endif
  return this->new_hw_delegate_(data_rate, bit_order, mode, cs_pin, release_device, write_only);
}

void SPIComponent::unregister_device(SPIClient *device) {
  if (device->delegate_ == SPIDelegate::NULL_DELEGATE) {
    if (this->is_ready()) {
      ESP_LOGE(TAG, "Device not registered");
    }
    return;
  }
  delete device->delegate_;  // NOLINT
  device->delegate_ = SPIDelegate::NULL_DELEGATE;
}

void SPIComponent::setup() {
  if (this->sdo_pin_ == nullptr)
    this->sdo_pin_ = NullPin::NULL_PIN;
  if (this->sdi_pin_ == nullptr)
    this->sdi_pin_ = NullPin::NULL_PIN;
  if (this->clk_pin_ == nullptr) {
    this->mark_failed(LOG_STR("No clock pin"));
    return;
  }

#ifdef USE_SPI_SOFTWARE
  if (!this->using_hw_) {
    setup_output_pin(this->clk_pin_, true);
    this->sdo_pin_->setup();
    this->sdi_pin_->setup();
    return;
  }
#endif
  if (!this->setup_hw_bus_())
    this->mark_failed(LOG_STR("Unable to allocate SPI interface"));
}

void SPIComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "SPI bus:");
  LOG_PIN("  CLK Pin: ", this->clk_pin_);
  LOG_PIN("  SDI Pin: ", this->sdi_pin_);
  LOG_PIN("  SDO Pin: ", this->sdo_pin_);
  for (size_t i = 0; i != this->data_pins_.size(); i++) {
    ESP_LOGCONFIG(TAG, "  Data pin %zu: GPIO%d", i, this->data_pins_[i]);
  }
  if (!this->is_ready()) {
    return;
  }
  if (this->using_hw_) {
    ESP_LOGCONFIG(TAG, "  Using HW SPI: %s", this->interface_name_);
  } else {
    ESP_LOGCONFIG(TAG, "  Using software SPI");
  }
}

void SPIDelegateDummy::begin_transaction() { ESP_LOGE(TAG, "SPI device not set up, or its bus failed"); }

#ifdef USE_SPI_SOFTWARE
void SPIDelegateBitBash::begin_transaction() {
  // Setup or another device can leave the clock at the other level, and the device would count that edge
  this->clk_pin_->digital_write(this->clock_polarity_);
  SPIDelegate::begin_transaction();
}

uint8_t SPIDelegateBitBash::transfer(uint8_t data) { return this->transfer_(data, 8); }

void SPIDelegateBitBash::write(uint16_t data, size_t num_bits) { this->transfer_(data, num_bits); }

uint16_t SPIDelegateBitBash::transfer_(uint16_t data, size_t num_bits) {
  // Clock starts out at idle level
  this->clk_pin_->digital_write(clock_polarity_);
  uint16_t out_data = 0;

  for (uint8_t i = 0; i != num_bits; i++) {
    const uint8_t shift = this->bit_order_ == BIT_ORDER_MSB_FIRST ? num_bits - 1 - i : i;

    if (clock_phase_ == CLOCK_PHASE_LEADING) {
      // sampling on leading edge
      this->sdo_pin_->digital_write(data & (1 << shift));
      this->cycle_clock_();
      out_data |= uint16_t(this->sdi_pin_->digital_read()) << shift;
      this->clk_pin_->digital_write(!this->clock_polarity_);
      this->cycle_clock_();
      this->clk_pin_->digital_write(this->clock_polarity_);
    } else {
      // sampling on trailing edge
      this->cycle_clock_();
      this->clk_pin_->digital_write(!this->clock_polarity_);
      this->sdo_pin_->digital_write(data & (1 << shift));
      this->cycle_clock_();
      out_data |= uint16_t(this->sdi_pin_->digital_read()) << shift;
      this->clk_pin_->digital_write(this->clock_polarity_);
    }
  }
  App.feed_wdt();
  return out_data;
}
#endif  // USE_SPI_SOFTWARE

#if !defined(USE_ESP32) && !defined(USE_ARDUINO) && !defined(USE_ZEPHYR)
// Stub for unsupported platforms (host, etc.) - hardware SPI is unavailable
bool SPIComponent::setup_hw_bus_() { return false; }

SPIDelegate *SPIComponent::new_hw_delegate_(uint32_t data_rate, SPIBitOrder bit_order, SPIMode mode, GPIOPin *cs_pin,
                                            bool release_device, bool write_only) {
  return SPIDelegate::NULL_DELEGATE;
}
#endif

}  // namespace esphome::spi
