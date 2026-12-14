#pragma once

#include "lr2021_radio.h"
#include "esphome/components/spi/spi.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include <array>
#include <span>
#include <vector>

namespace esphome::lr2021 {

// The sub-GHz path; the same range as the frequency config option
static constexpr uint32_t MIN_FREQUENCY = 150000000;
static constexpr uint32_t MAX_FREQUENCY = 1090000000;

class LR2021Listener {
 public:
  // Called from loop(). The packet is borrowed until this returns; copy what you keep.
  // Listeners may send, change mode or configure. A send returns BUSY if another packet
  // is already waiting, which is then delivered by the next loop().
  virtual void on_packet(std::span<const uint8_t> packet, float rssi, float snr) = 0;
};

class LR2021 final : public Component {
 public:
  void set_spi_parent(spi::SPIComponent *parent) { this->radio_.bus().set_spi_parent(parent); }
  void set_cs_pin(GPIOPin *pin) { this->radio_.bus().set_cs_pin(pin); }
  void set_data_rate(uint32_t rate) { this->radio_.bus().set_data_rate(rate); }
  void set_mode(spi::SPIMode mode) { this->radio_.bus().set_mode(mode); }
  void set_bit_order(spi::SPIBitOrder order) { this->radio_.bus().set_bit_order(order); }
  void set_release_device(bool release) { this->radio_.bus().set_release_device(release); }
  void set_write_only(bool write_only) { this->radio_.bus().set_write_only(write_only); }
#ifdef USE_SPI_PSRAM_DMA
  void set_psram_dma(bool enable) { this->radio_.bus().set_psram_dma(enable); }
#endif
  void spi_teardown() { this->radio_.bus().teardown(); }
  size_t get_max_packet_size();
  float get_setup_priority() const override { return setup_priority::PROCESSOR; }
  void setup() override;
  void loop() override;
  void dump_config() override;
  void set_bandwidth(LR2021Bw bandwidth) { this->requested_profile_.bandwidth = bandwidth; }
  void set_bitrate(uint32_t bitrate) { this->requested_profile_.bitrate = bitrate; }
  void set_busy_pin(GPIOPin *busy_pin) { this->radio_.bus().set_busy_pin(busy_pin); }
  void set_coding_rate(uint8_t coding_rate) { this->requested_profile_.coding_rate = coding_rate; }
  void set_crc_enable(bool crc_enable) { this->requested_profile_.crc_enable = crc_enable; }
  void set_crc_inverted(bool crc_inverted) { this->requested_profile_.crc_inverted = crc_inverted; }
  void set_crc_size(uint8_t crc_size) { this->requested_profile_.crc_size = crc_size; }
  void set_crc_polynomial(uint16_t crc_polynomial) { this->requested_profile_.crc_polynomial = crc_polynomial; }
  void set_crc_initial(uint16_t crc_initial) { this->requested_profile_.crc_initial = crc_initial; }
  void set_whitening_enable(bool whitening_enable) { this->requested_profile_.whitening_enable = whitening_enable; }
  void set_whitening_initial(uint16_t whitening_initial) {
    this->requested_profile_.whitening_initial = whitening_initial;
  }
  void set_deviation(uint32_t deviation) { this->requested_profile_.deviation = deviation; }
  void set_irq_pin(GPIOPin *irq_pin) { this->radio_.set_irq_pin(irq_pin); }
  void set_irq_dio(uint8_t irq_dio) { this->requested_profile_.irq_dio = irq_dio; }
  void set_frequency(uint32_t frequency) { this->requested_profile_.frequency = frequency; }
  // Mode changes are ignored with a warning unless the radio is idle and configured.
  void set_mode_rx();
  void set_mode_tx();
  void set_mode_standby(LR2021StandbyMode mode);
  void set_mode_sleep(bool cold = false);
  void set_modulation(uint8_t modulation) { this->requested_profile_.modulation = modulation; }
  void set_pa_power(int8_t power) { this->requested_profile_.pa_power = power; }
  void set_pa_ramp(uint8_t ramp) { this->requested_profile_.pa_ramp = ramp; }
  void set_payload_length(uint8_t payload_length) { this->requested_profile_.payload_length = payload_length; }
  void set_preamble_detect(uint16_t preamble_detect) { this->requested_profile_.preamble_detect = preamble_detect; }
  void set_preamble_size(uint16_t preamble_size) { this->requested_profile_.preamble_size = preamble_size; }
  void set_regulator(uint8_t regulator) { this->requested_profile_.regulator = regulator; }
  void set_rst_pin(GPIOPin *rst_pin) { this->radio_.set_rst_pin(rst_pin); }
  void set_rx_boost(uint8_t rx_boost) { this->requested_profile_.rx_boost = rx_boost; }
  void set_rx_start(bool rx_start) { this->requested_profile_.rx_start = rx_start; }
  void set_shaping(uint8_t shaping) { this->requested_profile_.shaping = shaping; }
  void set_spreading_factor(uint8_t spreading_factor) { this->requested_profile_.spreading_factor = spreading_factor; }
  void set_sync_value(const std::vector<uint8_t> &sync_value) { this->requested_profile_.set_sync_value(sync_value); }
  void set_tcxo_voltage(uint8_t tcxo_voltage) { this->requested_profile_.tcxo_voltage = tcxo_voltage; }
  void set_tcxo_delay(uint32_t tcxo_delay) { this->requested_profile_.tcxo_delay = tcxo_delay; }
  // Calibrates the receiver front end for the frequency now set
  void run_image_cal();
  // Moves the radio to another frequency without a reset, then receives or sleeps as configured. Ignored unless idle;
  // an unconfigured or cold-sleeping radio gets it at its next configuration. A move of 20 MHz or more from the
  // frequency calibrated for calibrates the front end again.
  void retune(uint32_t frequency);
  // The settings from the configuration.
  const RadioProfile &get_requested_profile() const { return this->requested_profile_; }
  // Configures the radio with another profile, such as another modulation, until it is called again with null to go
  // back to the configured one. While another profile is applied, received packets go only to its owner, not to the
  // other listeners. Returns false if the radio is sending or not set up, leaving the profile as it was.
  bool apply_profile(const RadioProfile *profile, LR2021Listener *owner);
  LR2021Listener *get_profile_owner() const { return this->profile_owner_; }
  // Mode changes and configuration are allowed during RX callbacks when the radio
  // is available; they never modify the borrowed packet buffer.
  void configure();
  LR2021Error transmit_packet(const uint8_t *data, size_t len);
  LR2021Error transmit_packet(const std::vector<uint8_t> &packet) {
    return this->transmit_packet(packet.data(), packet.size());
  }
  // Main-loop context only. LR2021_ERROR_NONE accepts one operation and promises one completion.
  // Data is copied into the chip FIFO before return; listener must outlive completion.
  // Pending RX rejects admission with BUSY and is delivered by a later loop().
  // Timeout: 1..262143 ms. SPI/BUSY waits are synchronous; airtime is asynchronous.
  [[nodiscard]] LR2021Error start_transmit_async(LR2021TransmitListener *listener, const uint8_t *data, size_t len,
                                                 uint32_t timeout_ms = 4000);
  [[nodiscard]] LR2021Error start_transmit_async(LR2021TransmitListener *listener, const std::vector<uint8_t> &packet,
                                                 uint32_t timeout_ms = 4000) {
    return this->start_transmit_async(listener, packet.data(), packet.size(), timeout_ms);
  }
  // Normal completion runs in loop(); cancellation completes synchronously in its caller.
  bool cancel_transmit_async(LR2021TransmitListener *listener);
  bool is_transmitting() const { return this->radio_.is_transmitting(); }
  // Listeners must request a slot from their to_code: lr2021.request_listener_slot(radio)
  SLOT_LIST(LR2021Listener, listeners_, register_listener, LR2021_LISTENER_COUNT)
  // True while a packet is being received, or has been received and not yet read; sending would lose it.
  bool is_receiving() { return this->radio_.is_receiving(); }
  // The power on the channel, in dBm, while the radio listens with no packet arriving, which is the noise floor;
  // NAN while it sends, sleeps or receives a packet
  float get_rssi_instant() { return this->radio_.read_rssi_instant(); }
  template<typename F> void add_on_packet_callback(F &&callback) {
    this->packet_callback_.add(std::forward<F>(callback));
  }

 private:
  void change_mode_(ModeCommand command, uint8_t arg = 0);
  // The only place that runs user code for a radio operation: loop scheduling, then status,
  // then the completion or packet listeners. LR2021Radio has already committed its state.
  void apply_(const RadioEffects &effects);
  void watch_configuration_();
  const RadioProfile &profile_() const {
    return this->profile_owner_ != nullptr ? this->alternate_profile_ : this->requested_profile_;
  }
  RadioProfile &active_profile_() {
    return this->profile_owner_ != nullptr ? this->alternate_profile_ : this->requested_profile_;
  }
  LR2021Error start_transmit_(LR2021TransmitListener *listener, const uint8_t *data, size_t len, uint32_t timeout_ms);
  LR2021Radio radio_;
  RadioProfile requested_profile_;
  char version_[16]{};
  LazyCallbackManager<void(ByteView, float, float)> packet_callback_;
  std::array<uint8_t, LR2021_MAX_PACKET_SIZE> packet_;
  bool rx_dispatching_{false};
  bool cold_sleep_{false};
  bool reconfigure_pending_{false};
  RadioProfile alternate_profile_;
  LR2021Listener *profile_owner_{nullptr};
};

}  // namespace esphome::lr2021
