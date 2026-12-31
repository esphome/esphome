#include "cmt2300a_bus.h"
#include "cmt2300a_reg.h"
#include "esphome/core/hal.h"

namespace esphome::cmt2300a {

// The datasheet asks for one clock cycle between the chip select and the first clock edge, but below 2 us the chip
// loses bytes at any clock
static constexpr uint32_t FIFO_LEAD_US = 4;
// The chip updates its FIFO flags in the pauses around each FIFO byte: more than 2 us before the chip select goes high,
// and more than 4 us until it goes low again
static constexpr uint32_t FIFO_HOLD_US = 3;
static constexpr uint32_t FIFO_PAUSE_US = 5;

void CMT2300ABus::setup() {
  // Both chip selects must be high before the first transfer
  this->registers_.spi_setup();
  this->fifo_.spi_setup();
}

void CMT2300ABus::write_register(uint8_t reg, uint8_t value) { this->registers_.write_register(reg, value); }

uint8_t CMT2300ABus::read_register(uint8_t reg) { return this->registers_.read_register(reg | READ_FLAG); }

void CMT2300ABus::write_fifo(const uint8_t *data, size_t len) {
  for (size_t i = 0; i < len; i++) {
    this->begin_fifo_byte_();
    this->fifo_.write_array(&data[i], 1);
    this->end_fifo_byte_();
  }
}

void CMT2300ABus::read_fifo(uint8_t *data, size_t len) {
  for (size_t i = 0; i < len; i++) {
    this->begin_fifo_byte_();
    this->fifo_.read_array(&data[i], 1);
    this->end_fifo_byte_();
  }
}

void CMT2300ABus::begin_fifo_byte_() {
  this->fifo_.enable();
  delayMicroseconds(FIFO_LEAD_US);
}

void CMT2300ABus::end_fifo_byte_() {
  delayMicroseconds(FIFO_HOLD_US);
  this->fifo_.disable();
  delayMicroseconds(FIFO_PAUSE_US);
}

}  // namespace esphome::cmt2300a
