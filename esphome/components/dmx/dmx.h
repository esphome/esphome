#pragma once
#include <array>
#include <atomic>
#include <cmath>

#include <bitset>
#include <cstddef>
#include <cstdint>

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#ifdef USE_ESP32
#include "esphome/components/uart/uart_component_esp_idf.h"
#endif

#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif

#if defined(USE_SENSOR) && defined(USE_NUMBER)
#include "esphome/components/number/number.h"
#endif

#if __has_include(<esp_dmx.h>)
#include <esp_dmx.h>
#include "driver/uart.h"

#ifdef USE_ESP32
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#define ESPHOME_DMX_HAS_RX_TASK
#endif

#if __has_include(<rdm/responder.h>)
#include <rdm/responder.h>
#include "rdm/responder/include/utils.h"
#define ESPHOME_DMX_HAS_RDM
#endif

#else
#ifndef CLANG_TIDY
#error "DMX requires esp_dmx.h; check the esp_dmx component dependency"
#endif

using dmx_port_t = int;

struct DmxConfigT {
  uint16_t root_device_parameter_count{32};
  uint16_t product_category{0};
};
using dmx_config_t = DmxConfigT;

struct DmxPacketT {
  int err;
  int sc;
  size_t size;
  bool is_rdm;
};
using dmx_packet_t = DmxPacketT;

struct DmxPersonalityT {
  int id;
  const char *name;
};
using dmx_personality_t = DmxPersonalityT;

static constexpr size_t DMX_PACKET_SIZE = 513;
static constexpr int DMX_OK = 0;
static constexpr int DMX_ERR_NOT_ENOUGH_SLOTS = 4;
static constexpr uint16_t RDM_PRODUCT_CATEGORY_DATA = 0x0800;
static constexpr dmx_config_t DMX_CONFIG_DEFAULT{};

inline bool dmx_driver_install(dmx_port_t, const dmx_config_t *, const dmx_personality_t *, int) { return true; }
inline bool dmx_driver_delete(dmx_port_t) { return true; }
inline bool dmx_set_pin(dmx_port_t, int, int, int) { return true; }
inline size_t dmx_read(dmx_port_t, void *, size_t) { return 0; }
inline size_t dmx_receive_num(dmx_port_t, dmx_packet_t *, size_t, int) { return 0; }
inline size_t dmx_write(dmx_port_t, const void *, size_t) { return 0; }
inline size_t dmx_send_num(dmx_port_t, size_t) { return 0; }
inline bool dmx_wait_sent(dmx_port_t, int) { return true; }
inline bool uart_is_driver_installed(dmx_port_t) { return false; }

#endif

#ifndef DMX_STATIC_SENSOR_COUNT
static constexpr size_t DMX_STATIC_SENSOR_COUNT = 0;
#endif

#ifndef DMX_DYNAMIC_SENSOR_COUNT
static constexpr size_t DMX_DYNAMIC_SENSOR_COUNT = 0;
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

#ifdef ESPHOME_DMX_HAS_RDM
enum class RdmChannelType : uint8_t {
  RDM_CHANNEL_TYPE_FIXED,
  RDM_CHANNEL_TYPE_DYNAMIC,
};

struct RdmChannel {
  RdmChannelType type{RdmChannelType::RDM_CHANNEL_TYPE_FIXED};
  uint16_t dmx_address{1};
  uint8_t rdm_registration_flags{0};
#if defined(USE_SENSOR) && defined(USE_NUMBER)
  number::Number *number_entity{nullptr};
  uint16_t last_number_address{0};
  uint16_t pending_rdm_address{0};
  uint16_t pending_number_address{0};
  bool pending_number_address_valid{false};
  bool number_state_initialized{false};
  bool rdm_confirmation_pending{false};
  uint32_t rdm_confirmation_started{0};
#endif
#ifdef USE_SENSOR
  sensor::Sensor *sensor_entity{nullptr};
#endif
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
#ifdef USE_ESP32
    uart::reserve_uart_num(uart_num);
#endif
  }
  void set_mode(DMXMode mode) { this->mode_ = mode; }
  void set_tx_interval(uint32_t ms) { this->tx_interval_ms_ = ms; }

  void set_rdm_enabled(bool enabled) { this->rdm_enabled_ = enabled; }

  // Received and transmitted universes are deliberately kept separate.
  uint8_t get_rx_channel(uint16_t channel) const;
  uint8_t get_tx_channel(uint16_t channel) const;

  void set_slot(uint16_t channel, uint8_t value);
  // Sets a slot from a float level (0.0..1.0); out-of-range values are clamped, NaN is treated as 0.
  void set_slot_level(uint16_t channel, float level);
  void set_slots(uint16_t first_channel, const uint8_t *values, size_t count);

  void set_timeout(uint32_t timeout) { this->timeout_ms_ = timeout; }

#ifdef USE_SENSOR
  SLOT_LIST_REQUIRES(DMX_STATIC_SENSOR_COUNT)
  void register_channel_sensor(uint16_t channel, sensor::Sensor *sens) {
    this->static_sensors_.push_back({channel, sens});
#ifdef ESPHOME_DMX_HAS_RDM
    RdmChannel binding{};
    binding.type = RdmChannelType::RDM_CHANNEL_TYPE_FIXED;
    binding.dmx_address = channel;
    binding.sensor_entity = sens;
    this->rdm_channels_.push_back(binding);
#endif
  }
#endif

#if defined(USE_SENSOR) && defined(USE_NUMBER)
  SLOT_LIST_REQUIRES(DMX_DYNAMIC_SENSOR_COUNT)

  void register_dynamic_channel_sensor(number::Number *channel_number, sensor::Sensor *sens) {
    this->dynamic_sensors_.push_back({channel_number, sens});

#ifdef ESPHOME_DMX_HAS_RDM
    RdmChannel binding{};
    binding.type = RdmChannelType::RDM_CHANNEL_TYPE_DYNAMIC;
    binding.number_entity = channel_number;
    binding.sensor_entity = sens;

    if (channel_number != nullptr && channel_number->has_state()) {
      const float state = channel_number->state;
      if (std::isfinite(state) && state >= 1.0f && state <= 512.0f && std::floor(state) == state) {
        binding.dmx_address = static_cast<uint16_t>(state);
      }
    }

    this->rdm_channels_.push_back(binding);
#endif
  }
#endif

 protected:
#ifdef USE_SENSOR
  void publish_inputs_(const std::bitset<513> &updated_channels);
#endif

#ifdef ESPHOME_DMX_HAS_RDM
  void setup_rdm_();
  void register_rdm_channels_();
  void sync_rdm_to_numbers_();
  void sync_numbers_to_rdm_();
#endif

#ifdef ESPHOME_DMX_HAS_RX_TASK
  struct RxPacket {
    size_t size;
    uint8_t data[DMX_PACKET_SIZE];
  };

  void mark_rx_frame_received_();
  static void rx_task_(void *arg);
#endif

  void publish_timeout_();
  void send_universe_();

  int tx_pin_{-1};
  int rx_pin_{-1};
  int rts_pin_{-1};
  int uart_num_{1};

  uint32_t last_rx_ms_{0};

  // Timeout disabled by default.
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

  bool rdm_enabled_{true};

#ifdef ESPHOME_DMX_HAS_RX_TASK
  TaskHandle_t rx_task_handle_{nullptr};

  // The RX task writes new slot values; the loop processes them later.
  SemaphoreHandle_t rx_cache_mutex_{nullptr};
  uint8_t rx_cache_data_[DMX_PACKET_SIZE]{};
  std::bitset<513> rx_pending_channels_{};
  std::atomic<uint32_t> rx_last_frame_ms_{0};
  std::atomic_bool rx_frame_pending_{false};
#endif

#ifdef ESPHOME_DMX_HAS_RDM
  [[no_unique_address]] SlotList<RdmChannel, DMX_STATIC_SENSOR_COUNT + DMX_DYNAMIC_SENSOR_COUNT> rdm_channels_{};

  [[no_unique_address]] SlotList<std::array<char, 33>, DMX_STATIC_SENSOR_COUNT + DMX_DYNAMIC_SENSOR_COUNT>
      rdm_descriptions_{};

  [[no_unique_address]] SlotList<rdm_parameter_definition_t, DMX_STATIC_SENSOR_COUNT + DMX_DYNAMIC_SENSOR_COUNT>
      rdm_definitions_{};

  SemaphoreHandle_t rdm_mutex_{nullptr};

  std::atomic_bool rdm_update_pending_{false};
#endif

 private:
  // Tracks which DMX channels have been received since the last timeout.
  // Index 0 is reserved for the DMX start code.
  std::bitset<513> received_channels_{};
};

}  // namespace esphome::dmx
