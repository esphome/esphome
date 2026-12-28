#pragma once

#include "esphome/components/spi/spi.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include <array>
#include <span>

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

enum class LR1110Mode : uint8_t {
  LR1110_MODE_STANDBY,
  LR1110_MODE_RX,
  LR1110_MODE_SLEEP,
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
  void set_rx_start(bool rx_start) {
    this->mode_ = rx_start ? LR1110Mode::LR1110_MODE_RX : LR1110Mode::LR1110_MODE_STANDBY;
  }
  void set_tcxo(uint8_t voltage, uint32_t delay_steps) {
    this->tcxo_voltage_ = voltage;
    this->tcxo_delay_steps_ = delay_steps;
  }
  // The parameters of the command that makes the radio's outputs an antenna switch
  void set_rf_switch(const std::array<uint8_t, 8> &params) { this->rf_switch_ = params; }
  // In steps of 1/32768 s
  void set_transmit_timeout(uint32_t steps) { this->transmit_timeout_steps_ = steps; }

  /// Send one packet and wait until it is on the air. The radio then listens again if it was receiving,
  /// and stays in standby if it was asleep.
  LR1110Error transmit_packet(const uint8_t *data, size_t len);
  // A mode asked for while the radio recovers from an error is set once it works again
  void set_mode_rx() { this->set_mode_(LR1110Mode::LR1110_MODE_RX); }
  void set_mode_standby() { this->set_mode_(LR1110Mode::LR1110_MODE_STANDBY); }
  /// Keeps the settings; any later mode change or transmit wakes the radio
  void set_mode_sleep() { this->set_mode_(LR1110Mode::LR1110_MODE_SLEEP); }

  using PacketCallback = void (*)(const ByteView &, const float &, const float &);
#ifdef USE_LR1110_PACKET_TRIGGER
  void set_on_packet(PacketCallback callback) { this->on_packet_ = callback; }
#endif

 protected:
  void command_(uint16_t opcode, std::span<const uint8_t> params = {}, std::span<const uint8_t> data = {});
  // The answer follows in its own chip-select window, after a status byte that reports a rejected query
  void query_(uint16_t opcode, std::span<const uint8_t> params, std::span<uint8_t> response);
  // Waits until the radio is ready, then selects it; false skips the command
  bool select_();
  void deselect_();
  // Reads until the end of the open chip-select window
  void read_zeros_(std::span<uint8_t> response);
  bool wait_while_busy_(uint32_t timeout_ms);
  uint32_t busy_timeout_ms_() const;
  // The transmit timeout rounded up to whole milliseconds
  uint32_t transmit_timeout_ms_() const { return (this->transmit_timeout_steps_ * 125 + 4095) / 4096; }
  bool usable_() const { return this->is_ready() && this->command_ok_; }
  const LogString *configure_();
  // Reads and clears the errors; returns the reason if there are any, besides a failed image calibration after one
  const LogString *check_errors_(bool after_image_calibration);
  uint32_t read_irq_();
  void clear_irq_(uint32_t irq);
  void write_packet_params_(uint8_t length);
  // Brings the radio into mode_, or starts the recovery if a command fails
  void resume_();
  void schedule_rx_check_(uint32_t delay_ms);
  // Reads whether the radio refused the last SET_RX, once it is ready
  void check_rx_();
  // Clears the warning if the radio is in mode_, otherwise starts the recovery unless it already runs
  void finish_resume_();
  // Reads the interrupts and handles them: delivers an intact packet, or restarts after an error
  void service_irq_();
  void read_packet_();
  void set_mode_(LR1110Mode mode);

  GPIOPin *busy_pin_{nullptr};
  GPIOPin *irq_pin_{nullptr};
  GPIOPin *rst_pin_{nullptr};
#ifdef USE_LR1110_PACKET_TRIGGER
  PacketCallback on_packet_{nullptr};
#endif
  uint32_t frequency_{0};
  uint32_t tcxo_delay_steps_{0};
  uint32_t transmit_timeout_steps_{0};
  uint16_t preamble_size_{8};
  uint16_t firmware_version_{0};
  // The low bits of millis() when the waiting receive check was scheduled; it spans less than 2 s
  uint16_t rx_check_start_{0};
  std::array<uint8_t, 4> modulation_{};
  std::array<uint8_t, 8> rf_switch_{};
  uint8_t hardware_version_{0};
  uint8_t sync_word_{0};
  uint8_t tcxo_voltage_{0};
  int8_t pa_power_{0};
  // The mode last asked for
  LR1110Mode mode_{LR1110Mode::LR1110_MODE_RX};
  bool crc_enable_{false};
  bool rx_boosted_gain_{false};
  bool command_ok_{true};
  bool asleep_{false};
  // Whether a receive check waits; the scheduler cannot say whether a timeout waits
  bool rx_check_waiting_{false};
};

}  // namespace esphome::lr1110
