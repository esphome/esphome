#include "cmt2300a_bus.h"
#include "esphome/core/hal.h"

namespace esphome::cmt2300a {

// The datasheet asks for one clock cycle between the chip select and the first clock edge, but below 2 us the chip
// loses bytes at any clock
static constexpr uint32_t FIFO_LEAD_US = 4;
// The chip updates its FIFO flags in the pauses around each FIFO byte: more than 2 us before the chip select goes high,
// and more than 4 us until it goes low again
static constexpr uint32_t FIFO_HOLD_US = 3;
static constexpr uint32_t FIFO_PAUSE_US = 5;
// Not in the datasheet: a byte written within about 10 us after the FIFO was cleared is lost
static constexpr uint32_t FIFO_CLEAR_US = 20;

void CMT2300ABus::bus_setup_() {
  // Both chip selects must be high before the first transfer
  this->register_device_.spi_setup();
  this->fifo_device_.spi_setup();
}

void CMT2300ABus::clear_fifo_(CMT2300AFifoClear fifo_clear) {
  this->write_register_(REG_FIFO_CLEAR, fifo_clear);
  delayMicroseconds(FIFO_CLEAR_US);
}

void CMT2300ABus::write_fifo_(const uint8_t *data, size_t len) {
  for (size_t i = 0; i < len; i++) {
    this->begin_fifo_byte_();
    this->fifo_device_.write_array(&data[i], 1);
    this->end_fifo_byte_();
  }
}

void CMT2300ABus::read_fifo_(uint8_t *data, size_t len) {
  for (size_t i = 0; i < len; i++) {
    this->begin_fifo_byte_();
    this->fifo_device_.read_array(&data[i], 1);
    this->end_fifo_byte_();
  }
}

void CMT2300ABus::begin_fifo_byte_() {
  this->fifo_device_.enable();
  delayMicroseconds(FIFO_LEAD_US);
}

void CMT2300ABus::end_fifo_byte_() {
  delayMicroseconds(FIFO_HOLD_US);
  this->fifo_device_.disable();
  delayMicroseconds(FIFO_PAUSE_US);
}

}  // namespace esphome::cmt2300a
