#pragma once

#include "lr2021_reg.h"
#include "esphome/components/spi/spi.h"
#include <span>

namespace esphome::lr2021 {

// Persistent radio device. Call only from the main loop; spans are borrowed until return.
// Failures stick: after a BUSY timeout every exchange is skipped until the next begin(),
// so a command sequence checks ok() once instead of after every command.
//
// A command is a 16 bit opcode and its parameters, in one selected interval. A read is that
// command, then a second interval that clocks out two status bytes and the reply.
class LR2021SpiDevice {
 public:
  LR2021SpiDevice() = default;
  LR2021SpiDevice(const LR2021SpiDevice &) = delete;
  LR2021SpiDevice &operator=(const LR2021SpiDevice &) = delete;
  void set_spi_parent(spi::SPIComponent *parent) { this->device_.set_spi_parent(parent); }
  void set_cs_pin(GPIOPin *pin) { this->device_.set_cs_pin(pin); }
  void set_data_rate(uint32_t rate) { this->device_.set_data_rate(rate); }
  void set_mode(spi::SPIMode mode) { this->device_.set_mode(mode); }
  void set_bit_order(spi::SPIBitOrder order) { this->device_.set_bit_order(order); }
  void set_release_device(bool release) { this->device_.set_release_device(release); }
  void set_write_only(bool write_only) { this->device_.set_write_only(write_only); }
#ifdef USE_SPI_PSRAM_DMA
  void set_psram_dma(bool enable) { this->device_.set_psram_dma(enable); }
#endif

  void set_busy_pin(GPIOPin *pin) { this->busy_pin_ = pin; }
  GPIOPin *get_busy_pin() const { return this->busy_pin_; }
  GPIOPin *get_cs_pin() const { return this->device_.get_cs_pin(); }
  void setup() { this->device_.spi_setup(); }
  void teardown() { this->device_.spi_teardown(); }
  // Starts a command sequence with no recorded failure.
  void begin() { this->ok_ = true; }
  // False once any exchange since begin() timed out waiting for BUSY.
  bool ok() const { return this->ok_; }
  // Waits up to timeout_ms for BUSY to fall, as after a calibration; a timeout is a failure.
  void wait_ready(uint32_t timeout_ms);
  void command(uint16_t opcode, std::span<const uint8_t> params = {});
  // Leaves reply unchanged when the exchange is skipped or times out. status gets the two status bytes.
  void read(uint16_t opcode, std::span<const uint8_t> params, std::span<uint8_t> reply, uint8_t *status = nullptr);
  // The status bytes and the 32 bit interrupt flags, clocked out without a command
  void read_status(std::span<uint8_t, 6> status);
  // After a sleep command: BUSY stays high, and the next exchange wakes the radio first
  void set_asleep() { this->asleep_ = true; }
  bool asleep() const { return this->asleep_; }
  // The receive FIFO is read in the command's own interval, with no status bytes
  void read_fifo(std::span<uint8_t> data);

 private:
  class Device final : public spi::SPIDevice<spi::BIT_ORDER_MSB_FIRST, spi::CLOCK_POLARITY_LOW,
                                             spi::CLOCK_PHASE_LEADING, spi::DATA_RATE_8MHZ> {
   public:
    GPIOPin *get_cs_pin() const { return this->cs_; }
  };
  class Selection {
   public:
    explicit Selection(Device &device) : device_(device) { this->device_.enable(); }
    ~Selection() { this->device_.disable(); }
    Selection(const Selection &) = delete;
    Selection &operator=(const Selection &) = delete;

   private:
    Device &device_;
  };
  // Selects the radio, waking it from sleep, and waits for BUSY; false on a timeout
  bool wait_busy_(uint32_t timeout_ms);
  Device device_;
  GPIOPin *busy_pin_{nullptr};
  bool ok_{true};
  bool asleep_{false};
};

}  // namespace esphome::lr2021
