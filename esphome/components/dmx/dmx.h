
#pragma once

#include <bitset>
#include <cstddef>
#include <cstdint>

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

#ifdef USE_ESP32

#include "esphome/components/uart/uart_component_esp_idf.h"

#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif

#ifdef USE_NUMBER
#include "esphome/components/number/number.h"
#endif

#include <esp_dmx.h>
#include "driver/uart.h"

#ifndef DMX_STATIC_SENSOR_COUNT
static constexpr size_t DMX_STATIC_SENSOR_COUNT = 0;
#endif

#ifndef DMX_DYNAMIC_SENSOR_COUNT
static constexpr size_t DMX_DYNAMIC_SENSOR_COUNT = 0;
#endif

#ifndef DMX_TX_NUMBER_COUNT
static constexpr size_t DMX_TX_NUMBER_COUNT = 0;
#endif

namespace esphome::dmx {

enum class DMXMode : uint8_t {
  DMX_MODE_RX = 0,
  DMX_MODE_TX = 1,
};

#ifdef USE_SENSOR
struct StaticChannelSensor {
  uint16_t channel;
  sensor::Sensor *sensor;
};
#endif

#if defined(USE_SENSOR) && defined(USE_NUMBER)
struct DynamicChannelSensor {
  number::Number *channel_number;
  sensor::Sensor *sensor;
  uint16_t last_channel{0};
};
#endif

#ifdef USE_NUMBER
struct DMXTXNumber {
  uint16_t channel;
  number::Number *number;
};
#endif

class DMXComponent : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  void set_tx_pin(int pin) { this->tx_pin_ = pin; }
  void set_rx_pin(int pin) { this->rx_pin_ = pin; }
  void set_rts_pin(int pin) { this->rts_pin_ = pin; }

  void set_uart_num(uint8_t uart_num) {
    this->uart_num_ = uart_num;
    uart::reserve_uart_num(uart_num);
  }

  void set_mode(DMXMode mode) { this->mode_ = mode; }
  void set_tx_interval(uint32_t ms) { this->tx_interval_ms_ = ms; }

  // Received and transmitted universes are deliberately kept separate.
  uint8_t get_rx_channel(uint16_t channel) const;
  uint8_t get_tx_channel(uint16_t channel) const;

  void set_slot(uint16_t channel, uint8_t value);

  // Sets a slot from a float level (0.0..1.0); out-of-range values are clamped, NaN is treated as 0.
  void set_slot_level(uint16_t channel, float level);

  void set_slots(uint16_t first_channel, const uint8_t *values, size_t count);

  void set_rx_timeout(uint32_t timeout) { this->timeout_ms_ = timeout; }

#ifdef USE_SENSOR
  SLOT_LIST_REQUIRES(DMX_STATIC_SENSOR_COUNT)
  void register_channel_sensor(uint16_t channel, sensor::Sensor *sens) {
    this->static_sensors_.push_back({channel, sens});
  }
#endif

#if defined(USE_SENSOR) && defined(USE_NUMBER)
  SLOT_LIST_REQUIRES(DMX_DYNAMIC_SENSOR_COUNT)
  void register_dynamic_channel_sensor(number::Number *channel_number, sensor::Sensor *sens) {
    this->dynamic_sensors_.push_back({channel_number, sens});

    // Update the sensor immediately when the selected channel changes.
    if (channel_number != nullptr) {
      channel_number->add_on_state_callback([this, channel_number, sens](float) {
        for (auto &ds : this->dynamic_sensors_) {
          if (ds.channel_number == channel_number && ds.sensor == sens) {
            this->publish_dynamic_sensor_(ds, 0);
            break;
          }
        }
      });
    }
  }
#endif

#ifdef USE_NUMBER
  SLOT_LIST_REQUIRES(DMX_TX_NUMBER_COUNT)
  void register_tx_number(uint16_t channel, number::Number *number) { this->tx_numbers_.push_back({channel, number}); }
#endif

 protected:
#ifdef USE_SENSOR
  void publish_inputs_(size_t received_size);
#endif

#if defined(USE_SENSOR) && defined(USE_NUMBER)
  void publish_dynamic_sensor_(DynamicChannelSensor &ds, size_t received_size);
#endif

  void publish_timeout_();
  void send_universe_();

  int tx_pin_{-1};
  int rx_pin_{-1};
  int rts_pin_{-1};
  int uart_num_{1};

  uint32_t last_rx_ms_{0};

  // On timeout, sensors publish -1 to indicate loss of DMX signal.
  // Valid DMX channel values are 0..255.
  uint32_t timeout_ms_{0};
  bool rx_timeout_triggered_{false};

  dmx_port_t dmx_port_{};

  // Each buffer includes the DMX start code at index 0.
  // DMX channel 1 is at index 1.
  uint8_t rx_data_[DMX_PACKET_SIZE]{};
  uint8_t tx_data_[DMX_PACKET_SIZE]{};

  uint32_t last_tx_ms_{0};

  DMXMode mode_{DMXMode::DMX_MODE_RX};
  uint32_t tx_interval_ms_{25};

#ifdef USE_SENSOR
  [[no_unique_address]] SlotList<StaticChannelSensor, DMX_STATIC_SENSOR_COUNT> static_sensors_;

#ifdef USE_NUMBER
  [[no_unique_address]] SlotList<DynamicChannelSensor, DMX_DYNAMIC_SENSOR_COUNT> dynamic_sensors_;
#endif
#endif

#ifdef USE_NUMBER
  [[no_unique_address]] SlotList<DMXTXNumber, DMX_TX_NUMBER_COUNT> tx_numbers_;
#endif

 private:
  // Tracks which DMX channels have ever been received.
  // Index 0 is reserved for the DMX start code.
  std::bitset<513> received_channels_{};
};

}  // namespace esphome::dmx

#endif  // USE_ESP32
