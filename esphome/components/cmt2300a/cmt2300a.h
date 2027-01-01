#pragma once

#include "cmt2300a_bus.h"
#include "cmt2300a_reg.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include <span>
#include <vector>

namespace esphome::cmt2300a {

static constexpr size_t CMT2300A_MAX_PACKET_SIZE = 63;  // the 64 byte FIFO also holds the length byte
static constexpr int8_t NO_PA_POWER = INT8_MIN;

enum class CMT2300AError : uint8_t {
  CMT2300A_ERROR_NONE = 0,
  CMT2300A_ERROR_TIMEOUT,
  CMT2300A_ERROR_INVALID_PARAMS,
  CMT2300A_ERROR_NOT_READY,
  CMT2300A_ERROR_BUSY,
};

/// What packet_interface::RadioLink derives from.
class CMT2300AListener {
 public:
  /// \p packet is only valid during the call, and \p snr is always NAN.
  virtual void on_packet(std::span<const uint8_t> packet, float rssi, float snr) = 0;
};

class CMT2300A final : public Component, public CMT2300ABus {
 public:
  /// \p registers are the CONFIG_SIZE configuration registers, in flash.
  CMT2300A(const uint8_t *registers, InternalGPIOPin *interrupt_pin)
      : registers_(registers), interrupt_pin_(interrupt_pin) {}

  float get_setup_priority() const override { return setup_priority::PROCESSOR; }
  void setup() override;
  void loop() override;
  void dump_config() override;

  /// For dump_config() only; the registers hold the settings that are used.
  void set_settings(uint32_t frequency, uint32_t bitrate, uint32_t deviation) {
    this->frequency_ = frequency;
    this->bitrate_ = bitrate;
    this->deviation_ = deviation;
  }
  void set_payload_length(uint8_t payload_length) { this->payload_length_ = payload_length; }
  void set_crc_enable(bool crc_enable) { this->crc_enable_ = crc_enable; }
  void set_rx_start(bool rx_start) { this->idle_mode_ = this->start_mode_ = rx_start ? MODE_RX : MODE_SLEEP; }
  /// Sending is refused until this is called, as the registers then hold no output power.
  void set_pa_power(int8_t pa_power) { this->pa_power_ = pa_power; }

  // The radio stays in the mode until the next send; after it, rx_start decides again
  void set_mode_rx() { this->change_mode_(MODE_RX); }
  void set_mode_standby() { this->change_mode_(MODE_STANDBY); }
  void set_mode_sleep() { this->change_mode_(MODE_SLEEP); }
  CMT2300AError transmit_packet(const uint8_t *data, size_t len);
  CMT2300AError transmit_packet(const std::vector<uint8_t> &packet) {
    return this->transmit_packet(packet.data(), packet.size());
  }
  template<typename F> void add_on_packet_callback(F &&callback) {
    this->packet_callback_.add(std::forward<F>(callback));
  }
  void register_listener(CMT2300AListener *listener) {
    this->add_on_packet_callback(bind_method<&CMT2300AListener::on_packet>(listener));
  }
  /// True from the sync word of a packet until the packet has been read; sending would lose it.
  bool is_receiving() {
    return this->is_listening_() && (this->read_register_(REG_INT_FLAGS) & (INT_SYNC_OK | INT_PACKET_DONE)) != 0;
  }

 protected:
  // Setup and recovery
  // Resets the chip and sets it up. Returns the failure reason, or nullptr.
  const LogString *configure_();
  bool is_interrupt_pin_connected_();
  // False after a reset of the chip, such as by a drop of its supply
  bool has_settings_() { return this->read_register_(REG_INT_ENABLE) == INT_ENABLE_USED; }
  // Leaves the radio to check_radio_(), which configures it again
  void fail_(const LogString *reason);
  void check_radio_();

  // Modes
  uint8_t read_mode_() { return this->read_register_(REG_MODE_STATUS) & MODE_MASK; }
  // False if the chip did not enter the mode
  bool set_mode_(CMT2300AModeStatus mode);
  bool enter_idle_mode_();
  void change_mode_(CMT2300AModeStatus mode);

  // Packets
  void set_interrupt_(CMT2300AIntSource source, bool active_low = false);
  // Only in standby
  void prepare_packet_(CMT2300AIntSource source, uint8_t fifo_control, CMT2300AFifoClear fifo_clear);
  bool is_listening_() const { return this->configured_ && this->idle_mode_ == MODE_RX; }
  bool is_packet_waiting_() { return this->is_listening_() && this->interrupt_pin_->digital_read(); }
  bool has_fifo_data_() { return (this->read_register_(REG_FIFO_FLAGS) & RX_FIFO_NOT_EMPTY) != 0; }
  void receive_();
  // Returns the length, or 0 if there is no good packet
  uint8_t read_packet_(uint8_t *packet);
  CMT2300AError start_transmit_(const uint8_t *data, size_t len);
  CMT2300AError finish_transmit_();

  LazyCallbackManager<void(ByteView, float, float)> packet_callback_;
  const uint8_t *registers_;
  InternalGPIOPin *interrupt_pin_;
  uint32_t frequency_{0};
  uint32_t bitrate_{0};
  uint32_t deviation_{0};
  uint8_t payload_length_{0};
  int8_t pa_power_{NO_PA_POWER};
  bool crc_enable_{false};
  bool configured_{false};
  // The mode after setup and after each send, from rx_start
  CMT2300AModeStatus start_mode_{MODE_RX};
  // The mode the radio is meant to be in now, which a recovery restores
  CMT2300AModeStatus idle_mode_{MODE_RX};
};

}  // namespace esphome::cmt2300a
