#pragma once
#include "radio_profile.h"
#include "sx126x_spi_device.h"
#include <span>

namespace esphome::sx126x {
static constexpr size_t SX126X_MAX_PACKET_SIZE = 255;
enum class ConfigurationResult {
  CONFIGURATION_RESULT_OK,
  CONFIGURATION_RESULT_BUSY_TIMEOUT,
  CONFIGURATION_RESULT_UNSUPPORTED
};

// Encodes chip commands. No ESPHome lifecycle, callbacks, or raw SPI access.
// Commands record failure in the SPI device: callers start a sequence with begin()
// and check ok() at its end, or before acting on a value that was read.
class SX126xCommands {
 public:
  SX126xCommands() = default;
  SX126xCommands(const SX126xCommands &) = delete;
  SX126xCommands &operator=(const SX126xCommands &) = delete;
  SX126xSpiDevice &bus() { return this->spi_device_; }
  // Fills applied as it goes; only use it if the result is OK.
  [[nodiscard]] ConfigurationResult configure(const RadioProfile &profile, std::span<char, 16> version,
                                              AppliedProfile &applied);
  // Sets the payload length in the applied packet parameters and writes them.
  void set_packet_length(AppliedProfile &applied, uint8_t length);
  void calibrate_image(uint32_t frequency);
  void set_frequency(uint32_t frequency);
  void standby(SX126xStandbyMode mode);
  // With signal_sync_word, DIO1 also rises when a packet starts to arrive.
  void receive(bool signal_sync_word);
  // Ends the packet that is arriving after this many bytes. Setting the packet parameters undoes it.
  void set_receiving_length(uint8_t length);
  // How many bytes of the arriving packet are in the FIFO, if the reception began at the start of the FIFO.
  uint8_t received_bytes();
  uint8_t read_first_byte();
  void transmit(uint32_t timeout_ms = 0);
  void sleep(bool cold = false);
  void clear_irqs(uint16_t mask = 0xFFFF);
  // Returns 0 if the read was skipped or failed.
  uint16_t read_irq();
  void write_fifo(const uint8_t *data, size_t size);
  // Leaves the packet unchanged if a read fails. With CC1101 framing it is still raw, and old bytes may follow it. Such
  // a packet can also be complete without the chip knowing it.
  void read_packet(const AppliedProfile &applied, bool ended_by_chip, std::span<uint8_t, SX126X_MAX_PACKET_SIZE> packet,
                   uint8_t &length, float &rssi, float &snr);
  // The power on the channel at this moment, in dBm, while receiving
  float read_rssi_instant();
  // True if the last mode command put the chip in receive mode
  bool receiving() const { return this->receiving_; }
  static uint32_t bandwidth_hz(SX126xBw bw);
  // The time from the start of a preamble until the header (LoRa) or sync word (FSK) is valid, with one symbol or byte
  // to spare. With an implicit LoRa header no header is flagged, so it covers the whole packet.
  static uint32_t preamble_hold_ms(const RadioProfile &profile);
  static uint16_t ramp_us(uint8_t ramp);

 private:
  void read_opcode_(uint8_t opcode, uint8_t *data, uint8_t size);
  void write_opcode_(uint8_t opcode, const uint8_t *data, uint8_t size);
  void set_dio_irq_params_(uint16_t flags, uint16_t dio1);
  void read_register_(uint16_t reg, uint8_t *data, uint8_t size);
  void read_buffer_(uint8_t offset, std::span<uint8_t> data);
  void write_register_(uint16_t reg, const uint8_t *data, uint8_t size);
  static void encode_packet_params(const RadioProfile &profile, AppliedProfile &applied);
  SX126xSpiDevice spi_device_;
  bool receiving_{false};
  bool rx_boosted_gain_{false};
};
}  // namespace esphome::sx126x
