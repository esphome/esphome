#pragma once

#include "esphome/components/spi/spi.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include <array>
#include <span>
#include <vector>

namespace esphome::lr1110 {

static constexpr size_t LR1110_MAX_PACKET_SIZE = 255;

enum class LR1110Error : uint8_t {
  LR1110_ERROR_NONE = 0,
  LR1110_ERROR_NOT_READY,
  LR1110_ERROR_INVALID_LENGTH,
  LR1110_ERROR_BUSY,
  LR1110_ERROR_TIMEOUT,
  LR1110_ERROR_COMMAND,
};

// Levels of the radio's own switch outputs in each mode, one bit per output, lowest bit DIO5.
struct RfSwitchConfig {
  uint8_t enable;
  uint8_t standby;
  uint8_t rx;
  uint8_t tx;
  uint8_t tx_hp;
  uint8_t gnss;
  uint8_t wifi;
};

class LR1110 final : public Component,
                     public spi::SPIDevice<spi::BIT_ORDER_MSB_FIRST, spi::CLOCK_POLARITY_LOW, spi::CLOCK_PHASE_LEADING,
                                           spi::DATA_RATE_8MHZ> {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  void on_powerdown() override;
  float get_setup_priority() const override { return setup_priority::PROCESSOR; }

  void set_busy_pin(GPIOPin *pin) { this->busy_pin_ = pin; }
  void set_irq_pin(GPIOPin *pin) { this->irq_pin_ = pin; }
  void set_rst_pin(GPIOPin *pin) { this->rst_pin_ = pin; }
  void set_frequency(uint32_t frequency) { this->frequency_ = frequency; }
  // All register values are worked out by code generation
  void set_modulation(uint8_t spreading_factor, uint8_t bandwidth, uint8_t coding_rate, bool low_data_rate) {
    this->modulation_ = {spreading_factor, bandwidth, coding_rate, static_cast<uint8_t>(low_data_rate)};
  }
  void set_preamble_size(uint16_t size) { this->preamble_size_ = size; }
  void set_crc_enable(bool enable) { this->crc_enable_ = enable; }
  void set_sync_word(uint8_t sync_word) { this->sync_word_ = sync_word; }
  void set_pa_power(int8_t power) { this->pa_power_ = power; }
  void set_rx_boosted_gain(bool boosted) { this->rx_boosted_gain_ = boosted; }
  void set_rx_start(bool rx_start) { this->rx_start_ = rx_start; }
  void set_tcxo(uint8_t voltage, uint32_t delay_steps) {
    this->tcxo_voltage_ = voltage;
    this->tcxo_delay_steps_ = delay_steps;
  }
  void set_rf_switch(const RfSwitchConfig &config) { this->rf_switch_ = config; }
  void set_transmit_timeout(uint32_t timeout_ms) { this->transmit_timeout_ms_ = timeout_ms; }

  /// Send one packet and wait until it is on the air. The radio then listens again if rx_start is set.
  LR1110Error transmit_packet(const uint8_t *data, size_t len);
  LR1110Error transmit_packet(const std::vector<uint8_t> &packet) {
    return this->transmit_packet(packet.data(), packet.size());
  }
  void set_mode_rx();
  void set_mode_standby();
  /// Keeps the settings; any later mode change or transmit wakes the radio
  void set_mode_sleep();

  using PacketCallback = void (*)(const ByteView &, const float &, const float &);
#ifdef USE_LR1110_PACKET_TRIGGER
  void set_on_packet(PacketCallback callback) { this->on_packet_ = callback; }
#endif

 protected:
  void command_(uint16_t opcode, std::span<const uint8_t> params = {}, std::span<const uint8_t> data = {});
  // The answer follows in its own chip-select window, after one status byte
  void query_(uint16_t opcode, std::span<const uint8_t> params, std::span<uint8_t> response);
  // Waits until the radio is ready, then selects it; false skips the command
  bool select_();
  void deselect_();
  // Reads until the end of the open chip-select window
  void read_zeros_(std::span<uint8_t> response);
  bool wait_while_busy_(uint32_t timeout_ms);
  uint32_t busy_timeout_ms_() const;
  const LogString *configure_();
  // Reads and clears the errors; returns the reason if there are others than the tolerated ones
  const LogString *check_errors_(uint16_t tolerated);
  uint32_t read_irq_();
  void clear_irq_(uint32_t irq);
  void write_packet_params_(uint8_t length);
  void start_receive_();
  void resume_();
  void read_packet_();
  bool mode_change_allowed_();

  GPIOPin *busy_pin_{nullptr};
  GPIOPin *irq_pin_{nullptr};
  GPIOPin *rst_pin_{nullptr};
#ifdef USE_LR1110_PACKET_TRIGGER
  PacketCallback on_packet_{nullptr};
#endif
  uint32_t frequency_{0};
  uint32_t tcxo_delay_steps_{0};
  uint32_t transmit_timeout_ms_{0};
  uint16_t preamble_size_{8};
  uint16_t firmware_version_{0};
  std::array<uint8_t, 4> modulation_{};
  RfSwitchConfig rf_switch_{};
  uint8_t hardware_version_{0};
  uint8_t sync_word_{0};
  uint8_t tcxo_voltage_{0};
  int8_t pa_power_{0};
  bool crc_enable_{false};
  bool rx_boosted_gain_{false};
  bool rx_start_{true};
  bool command_ok_{true};
  bool asleep_{false};
  std::array<uint8_t, LR1110_MAX_PACKET_SIZE> packet_;
};

}  // namespace esphome::lr1110
