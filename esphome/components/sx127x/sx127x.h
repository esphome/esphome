#pragma once

#include "sx127x_reg.h"
#include "esphome/components/spi/spi.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include <array>
#include <span>
#include <vector>

namespace esphome::sx127x {

static constexpr size_t SX127X_MAX_PACKET_SIZE = 255;  // the payload length register is 8 bits
// Same range as the frequency config option
static constexpr uint32_t MIN_FREQUENCY = 137000000;
static constexpr uint32_t MAX_FREQUENCY = 1020000000;
#ifdef USE_SX127X_LONG_PACKET
// Each radio's own receive buffer, sized by code generation to the largest any configured radio needs
static constexpr size_t SX127X_PACKET_BUFFER_SIZE = SX127X_LONG_PACKET_BUFFER_SIZE;
#else
static constexpr size_t SX127X_PACKET_BUFFER_SIZE = SX127X_MAX_PACKET_SIZE;
#endif

enum SX127xBw : uint8_t {
  SX127X_BW_2_6,
  SX127X_BW_3_1,
  SX127X_BW_3_9,
  SX127X_BW_5_2,
  SX127X_BW_6_3,
  SX127X_BW_7_8,
  SX127X_BW_10_4,
  SX127X_BW_12_5,
  SX127X_BW_15_6,
  SX127X_BW_20_8,
  SX127X_BW_25_0,
  SX127X_BW_31_3,
  SX127X_BW_41_7,
  SX127X_BW_50_0,
  SX127X_BW_62_5,
  SX127X_BW_83_3,
  SX127X_BW_100_0,
  SX127X_BW_125_0,
  SX127X_BW_166_7,
  SX127X_BW_200_0,
  SX127X_BW_250_0,
  SX127X_BW_500_0,
};

enum class SX127xError {
  SX127X_ERROR_NONE = 0,
  SX127X_ERROR_TIMEOUT,
  SX127X_ERROR_INVALID_PARAMS,
  SX127X_ERROR_NOT_READY,
  SX127X_ERROR_BUSY,
  SX127X_ERROR_CANCELLED,
};

class SX127xTransmitListener {
 public:
  virtual void on_transmit_complete(SX127xError result) = 0;
};

// Driver state, not the chip's mode
enum class RadioState : uint8_t {
  // Before setup or after a failed mode change; configure() is retried every second
  RADIO_STATE_NEEDS_CONFIGURATION,
  // Receiving or sleeping as configured, or sending after the TX mode action (untracked)
  RADIO_STATE_IDLE,
  // A send is on air
  RADIO_STATE_TRANSMITTING,
  // A send found a received packet waiting; loop() delivers it
  RADIO_STATE_HOLDING_RX,
};

using payload_length_func_t = int32_t (*)(ByteView);

class SX127xListener {
 public:
  // Called from loop(); the packet is only valid until this returns
  virtual void on_packet(std::span<const uint8_t> packet, float rssi, float snr);
  // Listeners written for the vector signature keep compiling; the span form above forwards to it.
  // When the vector form is removed, make the span form pure virtual again.
  ESPDEPRECATED("Override on_packet(std::span<const uint8_t>, float, float) instead. Removed in 2027.6.0", "2026.12.0")
  virtual void on_packet(const std::vector<uint8_t> & /*packet*/, float /*rssi*/, float /*snr*/) {}
};

class SX127x final : public Component,
                     public spi::SPIDevice<spi::BIT_ORDER_MSB_FIRST, spi::CLOCK_POLARITY_LOW, spi::CLOCK_PHASE_LEADING,
                                           spi::DATA_RATE_8MHZ> {
 public:
  size_t get_max_packet_size();
  float get_setup_priority() const override { return setup_priority::PROCESSOR; }
  void setup() override;
  void loop() override;
  void dump_config() override;
  void set_afc_bandwidth(SX127xBw afc_bandwidth) { this->afc_bandwidth_ = afc_bandwidth; }
  void set_auto_cal(bool auto_cal) { this->auto_cal_ = auto_cal; }
  void set_bandwidth(SX127xBw bandwidth) { this->bandwidth_ = bandwidth; }
  void set_bitrate(uint32_t bitrate) { this->bitrate_ = bitrate; }
  void set_bitsync(bool bitsync) { this->bitsync_ = bitsync; }
  void set_coding_rate(uint8_t coding_rate) { this->coding_rate_ = coding_rate; }
  void set_crc_enable(bool crc_enable) { this->crc_enable_ = crc_enable; }
  void set_deviation(uint32_t deviation) { this->deviation_ = deviation; }
  void set_dio0_pin(GPIOPin *dio0_pin) { this->dio0_pin_ = dio0_pin; }
#ifdef USE_SX127X_LONG_PACKET
  void set_dio1_pin(GPIOPin *dio1_pin) { this->dio1_pin_ = dio1_pin; }
#endif
  void set_frequency(uint32_t frequency) { this->frequency_ = frequency; }
  // Ignored unless the radio is idle
  void set_mode_rx();
  void set_mode_tx();
  void set_mode_standby();
  void set_mode_sleep();
  void set_modulation(uint8_t modulation) { this->modulation_ = modulation; }
  void set_pa_pin(uint8_t pin) { this->pa_pin_ = pin; }
  void set_pa_power(uint8_t power) { this->pa_power_ = power; }
  void set_pa_ramp(uint8_t ramp) { this->pa_ramp_ = ramp; }
  void set_packet_mode(bool packet_mode) { this->packet_mode_ = packet_mode; }
#ifdef USE_SX127X_LONG_PACKET
  void set_payload_length(uint32_t payload_length);
  void set_payload_length_lambda(payload_length_func_t func) { this->payload_length_func_ = func; }
#else
  void set_payload_length(uint8_t payload_length) { this->payload_length_ = payload_length; }
#endif
  void set_preamble_errors(uint8_t preamble_errors) { this->preamble_errors_ = preamble_errors; }
  void set_preamble_polarity(uint8_t preamble_polarity) { this->preamble_polarity_ = preamble_polarity; }
  void set_preamble_size(uint16_t preamble_size) { this->preamble_size_ = preamble_size; }
  void set_preamble_detect(uint8_t preamble_detect) { this->preamble_detect_ = preamble_detect; }
  void set_rst_pin(GPIOPin *rst_pin) { this->rst_pin_ = rst_pin; }
  void set_rx_floor(float floor) { this->rx_floor_ = floor; }
  void set_rx_start(bool start) { this->rx_start_ = start; }
  void set_shaping(uint8_t shaping) { this->shaping_ = shaping; }
  void set_spreading_factor(uint8_t spreading_factor) { this->spreading_factor_ = spreading_factor; }
  void set_sync_value(const std::vector<uint8_t> &sync_value) { this->sync_value_ = sync_value; }
  void run_image_cal();
  // Moves the radio to another frequency without a reset, then receives or sleeps as configured. Ignored unless idle;
  // an unconfigured radio gets it at its next configuration. Run run_image_cal() after a band change.
  void retune(uint32_t frequency);
  // Ignored while a send is on air; discards a held packet
  void configure();
  SX127xError transmit_packet(const uint8_t *data, size_t len);
  SX127xError transmit_packet(const std::vector<uint8_t> &packet) {
    return this->transmit_packet(packet.data(), packet.size());
  }
  // On SX127X_ERROR_NONE, the listener is called once from loop()
  [[nodiscard]] SX127xError start_transmit_async(SX127xTransmitListener *listener, const uint8_t *data, size_t len,
                                                 uint32_t timeout_ms = 4000);
  [[nodiscard]] SX127xError start_transmit_async(SX127xTransmitListener *listener, const std::vector<uint8_t> &packet,
                                                 uint32_t timeout_ms = 4000) {
    return this->start_transmit_async(listener, packet.data(), packet.size(), timeout_ms);
  }
  // Completes the send with SX127X_ERROR_CANCELLED; false if the listener has none
  bool cancel_transmit_async(SX127xTransmitListener *listener);
  bool is_transmitting() const { return this->state_ == RadioState::RADIO_STATE_TRANSMITTING; }
  void register_listener(SX127xListener *listener) { this->listeners_.push_back(listener); }
  // True while a packet is being received, or has been received and not yet read; sending would lose it.
  bool is_receiving();
  // The power on the channel, in dBm, while the radio listens with no packet arriving, which is the noise floor;
  // NAN while it sends, sleeps or receives a packet
  float get_rssi_instant();
#ifdef USE_SX127X_PACKET_TRIGGER
  // Runs the on_packet automation after the listeners
  using PacketCallback = void (*)(const ByteView &, const float &, const float &);
  void set_on_packet(PacketCallback callback) { this->on_packet_ = callback; }
#endif

 protected:
  // Settings as last applied by configure(), used by sends and reception
  struct AppliedSettings {
    uint32_t frequency{0};
    uint32_t payload_length{0};
    // FSK: how long a detected preamble is taken as the start of a packet, while no sync word has followed
    uint32_t preamble_hold_ms{0};
    uint8_t modulation{0};
    bool packet_mode{false};
    bool rx_start{false};
    // LoRa at 500 kHz, which needs the errata settings in write_high_bw_optimize_()
    bool lora_500khz{false};
#ifdef USE_SX127X_LONG_PACKET
    uint16_t idle_timeout_ms{0};
    payload_length_func_t payload_length_func{nullptr};
#endif
  };
  struct TxOperation {
    SX127xTransmitListener *listener{nullptr};
    uint32_t started_ms{0};
    uint32_t timeout_ms{0};
  };
  // Each returns the failure reason, or nullptr
  const LogString *configure_radio_();
  const LogString *image_cal_();
  void configure_fsk_ook_();
  void configure_lora_();
  void write_high_bw_optimize_(uint32_t frequency);
  // False if the chip did not enter the mode
  bool set_mode_(uint8_t modulation, uint8_t mode);
  bool enter_rx_();
  bool enter_tx_();
  bool can_change_mode_();
  // False while a send is on air, a packet is held or a long packet is arriving
  bool can_retune_();
  void change_mode_(uint8_t mode);
  // Puts the radio back in RX or sleep after a send or a held packet
  bool restore_();
  // restore_() from standby
  bool resume_();
  // True if a received packet was left in the FIFO for loop()
  bool hold_received_();
  void write_frequency_(uint32_t frequency);
  // Retries configure() every second
  void fail_(const LogString *reason);
  bool packet_waiting_();
  void receive_();
  SX127xError start_transmit_(SX127xTransmitListener *listener, const uint8_t *data, size_t len, uint32_t timeout_ms);
  // True once the send has ended, with its outcome in result
  bool poll_transmit_(uint32_t now, SX127xError &result);
  SX127xError finish_transmit_(SX127xError result);
  void write_registers_(uint8_t reg, const uint8_t *data, size_t len);
  void write_register16_(uint8_t msb_reg, uint16_t value);
  void read_fifo_(std::span<uint8_t> packet);
  void write_register_(uint8_t reg, uint8_t value);
  void call_listeners_(std::span<const uint8_t> packet, float rssi, float snr);
  uint8_t read_register_(uint8_t reg);

#ifdef USE_SX127X_LONG_PACKET
  bool is_long_packet_mode_() const;
  void reset_long_packet_rx_();
  void restart_long_packet_rx_();
  void loop_long_packet_();
  void handle_long_packet_(uint8_t irq2);
  bool resolve_length_();
  void discard_too_long_(uint32_t length);
  void finish_long_packet_();
#endif
#ifdef USE_SX127X_PACKET_TRIGGER
  PacketCallback on_packet_{nullptr};
#endif
  std::vector<SX127xListener *> listeners_;
  alignas(4) std::array<uint8_t, SX127X_PACKET_BUFFER_SIZE> packet_;
  std::vector<uint8_t> sync_value_;
  AppliedSettings applied_;
  TxOperation tx_;
#ifdef USE_SX127X_LONG_PACKET
  payload_length_func_t payload_length_func_{nullptr};
  GPIOPin *dio1_pin_{nullptr};
#endif
  GPIOPin *dio0_pin_{nullptr};
  GPIOPin *rst_pin_{nullptr};
  SX127xBw afc_bandwidth_{SX127X_BW_50_0};
  SX127xBw bandwidth_;
  uint32_t bitrate_;
  uint32_t deviation_;
  uint32_t frequency_;
  uint32_t payload_length_{0};
  uint32_t preamble_seen_ms_{0};  // when get_rssi_instant() first saw the current PreambleDetect flag
#ifdef USE_SX127X_LONG_PACKET
  uint32_t packet_last_byte_ms_{0};
  uint16_t packet_received_length_{0};
  uint16_t packet_expected_length_{0};
#endif
  uint16_t preamble_size_;
  uint8_t coding_rate_;
#ifdef USE_SX127X_LONG_PACKET
  uint8_t long_packet_rssi_{0};  // raw RSSI register
#endif
  uint8_t modulation_;
  uint8_t pa_pin_;
  uint8_t pa_power_;
  uint8_t pa_ramp_;
  uint8_t preamble_detect_;
  uint8_t preamble_errors_;
  uint8_t preamble_polarity_;
  uint8_t shaping_;
  uint8_t spreading_factor_;
  float rx_floor_;
  bool auto_cal_{false};
  bool bitsync_{false};
  bool crc_enable_{false};
  bool packet_mode_{false};
  bool rx_start_{false};
  bool reconfigure_pending_{false};
  bool preamble_seen_{false};
  RadioState state_{RadioState::RADIO_STATE_NEEDS_CONFIGURATION};
};

}  // namespace esphome::sx127x
