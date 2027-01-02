#pragma once

#include "cmt2300a_reg.h"
#include "esphome/components/spi/spi.h"

namespace esphome::cmt2300a {

class CMT2300ASpiDevice final : public spi::SPIDevice<spi::BIT_ORDER_MSB_FIRST, spi::CLOCK_POLARITY_LOW,
                                                      spi::CLOCK_PHASE_LEADING, spi::DATA_RATE_1MHZ> {
 public:
  GPIOPin *get_cs_pin() const { return this->cs_; }
};

/// The chip has two chip selects, for its registers and for its FIFO; each is an SPI device.
class CMT2300ABus {
 public:
  // Set up by code generation
  CMT2300ASpiDevice &get_register_device() { return this->register_device_; }
  CMT2300ASpiDevice &get_fifo_device() { return this->fifo_device_; }

 protected:
  void bus_setup_();
  void write_register_(uint8_t reg, uint8_t value) { this->register_device_.write_register(reg, value); }
  uint8_t read_register_(uint8_t reg) { return this->register_device_.read_register(reg | READ_FLAG); }
  void clear_fifo_(CMT2300AFifoClear fifo_clear);
  void write_fifo_(const uint8_t *data, size_t len);
  void read_fifo_(uint8_t *data, size_t len);
  void begin_fifo_byte_();
  void end_fifo_byte_();

  CMT2300ASpiDevice register_device_;
  CMT2300ASpiDevice fifo_device_;
};

}  // namespace esphome::cmt2300a
