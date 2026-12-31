#pragma once

#include "cmt2300a_bus.h"
#include "cmt2300a_reg.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include <span>
#include <vector>

namespace esphome::cmt2300a {

static constexpr size_t CMT2300A_MAX_PACKET_SIZE = 63;  // the 64 byte FIFO also holds the length byte

enum class CMT2300AError : uint8_t {
  CMT2300A_ERROR_NONE = 0,
  CMT2300A_ERROR_TIMEOUT,
  CMT2300A_ERROR_INVALID_PARAMS,
  CMT2300A_ERROR_NOT_READY,
  CMT2300A_ERROR_BUSY,
};

class CMT2300AListener {
 public:
  // Called from loop() with 1 to CMT2300A_MAX_PACKET_SIZE bytes, which are only valid until this returns.
  // snr is always NAN.
  virtual void on_packet(std::span<const uint8_t> packet, float rssi, float snr) = 0;
};

class CMT2300A final : public Component {
 public:
  /// \p registers are the CONFIG_SIZE configuration registers, in flash.
  CMT2300A(const uint8_t *registers, InternalGPIOPin *interrupt_pin)
      : registers_(registers), interrupt_pin_(interrupt_pin) {}

  // Each chip select is an SPI device of its own, set up by code generation
  CMT2300ASpiDevice &get_register_device() { return this->bus_.get_registers(); }
  CMT2300ASpiDevice &get_fifo_device() { return this->bus_.get_fifo(); }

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
  void set_rx_start(bool rx_start) { this->rx_start_ = rx_start; }
  /// Sending is refused until this is called, as the registers then hold no output power.
  void set_pa_power(int8_t pa_power) {
    this->pa_power_ = pa_power;
    this->can_send_ = true;
  }

  // Ignored unless the radio is configured
  void set_mode_rx();
  void set_mode_standby();
  void set_mode_sleep();
  CMT2300AError transmit_packet(const uint8_t *data, size_t len);
  CMT2300AError transmit_packet(const std::vector<uint8_t> &packet) {
    return this->transmit_packet(packet.data(), packet.size());
  }
#ifdef CMT2300A_LISTENER_COUNT
  /// Listeners must request a slot from their to_code: cmt2300a.request_listener_slot(radio_id).
  void register_listener(CMT2300AListener *listener);
#endif
  // True while a packet is being received, or has been received and not yet read; sending would lose it.
  bool is_receiving();
  template<typename F> void add_on_packet_callback(F &&callback) {
    this->packet_callback_.add(std::forward<F>(callback));
  }

 protected:
  void configure_();
  // Returns the failure reason, or nullptr
  const LogString *configure_radio_();
  // Retries configure_() every second
  void fail_(const LogString *reason);
  // False if the chip did not enter the mode
  bool set_mode_(CMT2300ACommand command, CMT2300AModeStatus mode);
  bool start_rx_();
  // After a send or configuring: receive if rx_start, else sleep
  bool restore_();
  void check_mode_();
  void receive_();
  CMT2300AError start_transmit_(const uint8_t *data, size_t len);
  void set_interrupt_source_(CMT2300AIntSource source);

  LazyCallbackManager<void(ByteView, float, float)> packet_callback_;
#ifdef CMT2300A_LISTENER_COUNT
  StaticVector<CMT2300AListener *, CMT2300A_LISTENER_COUNT> listeners_;
#endif
  CMT2300ABus bus_;
  const uint8_t *registers_;
  InternalGPIOPin *interrupt_pin_;
  uint32_t frequency_{0};
  uint32_t bitrate_{0};
  uint32_t deviation_{0};
  uint8_t payload_length_{0};
  int8_t pa_power_{0};
  bool can_send_{false};
  bool crc_enable_{false};
  bool rx_start_{true};
  bool configured_{false};
  // The radio should be in receive mode
  bool receiving_{false};
};

}  // namespace esphome::cmt2300a
