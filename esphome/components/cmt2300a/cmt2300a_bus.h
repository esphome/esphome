#pragma once

#include "esphome/components/spi/spi.h"
#include <cstddef>
#include <cstdint>

namespace esphome::cmt2300a {

class CMT2300ASpiDevice final : public spi::SPIDevice<spi::BIT_ORDER_MSB_FIRST, spi::CLOCK_POLARITY_LOW,
                                                      spi::CLOCK_PHASE_LEADING, spi::DATA_RATE_1MHZ> {
 public:
  GPIOPin *get_cs_pin() const { return this->cs_; }
};

/// The chip has two chip selects on one bus, for its registers and for its FIFO, and answers on the MOSI line.
class CMT2300ABus {
 public:
  CMT2300ASpiDevice &get_registers() { return this->registers_; }
  CMT2300ASpiDevice &get_fifo() { return this->fifo_; }

  void setup();
  void write_register(uint8_t reg, uint8_t value);
  uint8_t read_register(uint8_t reg);
  void write_fifo(const uint8_t *data, size_t len);
  void read_fifo(uint8_t *data, size_t len);

 protected:
  void begin_fifo_byte_();
  void end_fifo_byte_();

  CMT2300ASpiDevice registers_;
  CMT2300ASpiDevice fifo_;
};

}  // namespace esphome::cmt2300a
