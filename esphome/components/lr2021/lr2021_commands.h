#pragma once

#include "radio_profile.h"
#include "lr2021_spi_device.h"
#include <span>

namespace esphome::lr2021 {

static constexpr size_t LR2021_MAX_PACKET_SIZE = 255;

enum class ConfigurationResult {
  CONFIGURATION_RESULT_OK,
  CONFIGURATION_RESULT_BUSY_TIMEOUT,
  CONFIGURATION_RESULT_UNSUPPORTED,
  CONFIGURATION_RESULT_CALIBRATION_FAILED,
  // The oscillator did not start within the TCXO delay, so nothing could be calibrated
  CONFIGURATION_RESULT_TCXO_FAILED,
  CONFIGURATION_RESULT_COMMAND_FAILED,
};

// Encodes chip commands. No ESPHome lifecycle, callbacks, or raw SPI access.
// Commands record failure in the SPI device: callers start a sequence with begin()
// and check ok() at its end, or before acting on a value that was read.
class LR2021Commands {
 public:
  LR2021Commands() = default;
  LR2021Commands(const LR2021Commands &) = delete;
  LR2021Commands &operator=(const LR2021Commands &) = delete;
  LR2021SpiDevice &bus() { return this->spi_device_; }
  // After a reset: checks the chip and sets up its clock, regulator, interrupt pin and calibration. Fills version.
  [[nodiscard]] ConfigurationResult start(const RadioProfile &profile, std::span<char, 16> version);
  // Applies the profile's modulation and packet settings, then receives or sleeps as it says. Calibrates the front
  // end for the frequency unless calibrated_frequency is within CALIBRATION_SPAN of it. Fills applied as it goes;
  // only use it if the result is OK.
  [[nodiscard]] ConfigurationResult configure(const RadioProfile &profile, AppliedProfile &applied,
                                              uint32_t &calibrated_frequency);
  // Sets the payload length in the applied packet parameters and writes them.
  void set_packet_length(AppliedProfile &applied, uint8_t length);
  // Calibrates the receiver front end for the frequency; false if it failed
  bool calibrate_front_end(uint32_t frequency);
  void set_frequency(uint32_t frequency);
  void standby(uint8_t mode);
  // Receives one packet; the chip then falls back to standby until the next call
  void receive(const AppliedProfile &applied);
  // Counts the radio as receiving while a received packet waits to be read, after which RX starts again
  void await_read() { this->receiving_ = true; }
  void transmit(const AppliedProfile &applied, uint32_t timeout_ms = 0);
  void sleep(bool cold = false);
  // Whether the last mode command put the radio in RX, or await_read() was called since
  bool receiving() const { return this->receiving_; }
  void clear_irqs(uint32_t mask = IRQ_ALL);
  void clear_rx_fifo();
  uint16_t rx_fifo_level();
  // Returns 0 if the read was skipped or failed.
  uint32_t read_irq();
  void write_fifo(const uint8_t *data, size_t size);
  // Leaves the packet unchanged if a read fails.
  void read_packet(uint8_t modulation, std::span<uint8_t, LR2021_MAX_PACKET_SIZE> packet, uint8_t &length, float &rssi,
                   float &snr);
  // The power on the channel at this moment, in dBm, while receiving
  float read_rssi_instant();
  static uint32_t bandwidth_hz(LR2021Bw bw);
  // The time from the start of a preamble until the header (LoRa) or sync word (FSK) is valid, with one symbol or byte
  // to spare. With an implicit LoRa header no header is flagged, so it covers the whole packet.
  static uint32_t preamble_hold_ms(const RadioProfile &profile);
  static uint16_t ramp_us(uint8_t ramp);
  // The time on air of the profile's longest packet, in ms, rounded up
  static uint32_t max_airtime_ms(const RadioProfile &profile);
  // The front end calibration holds for this far either side of the frequency it was run for
  static constexpr uint32_t CALIBRATION_SPAN = 20000000;
  // The error flags read after the last calibration
  uint16_t calibration_errors() const { return this->calibration_errors_; }

 private:
  void write_u32_(uint16_t opcode, uint32_t value);
  void write_register_(uint32_t address, uint32_t value);
  void write_register_mask_(uint32_t address, uint32_t mask, uint32_t value);
  uint32_t read_register_(uint32_t address);
  uint16_t read_errors_();
  void set_dio_irq_(uint8_t dio, uint32_t irq);
  void set_rx_path_(uint8_t boost, uint32_t frequency);
  // Semtech's DC-DC settings for the modulation now applied, then the frequency again
  void apply_dcdc_workaround_(uint32_t frequency);
  void reset_dcdc_workaround_(uint32_t frequency);
  static void encode_packet_params(const RadioProfile &profile, AppliedProfile &applied);
  LR2021SpiDevice spi_device_;
  // How long the chip holds BUSY while the TCXO starts, from the start() profile
  uint32_t tcxo_wait_ms_{0};
  uint16_t calibration_errors_{0};
  bool receiving_{false};
};

}  // namespace esphome::lr2021
