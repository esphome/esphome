#include "dmx.h"
#include "esphome/core/log.h"
#include "esphome/core/application.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef USE_ESP32
#include "driver/uart.h"
#include "soc/soc_caps.h"
#endif

#ifdef ESPHOME_DMX_HAS_RDM
#include "dmx/include/service.h"
#include "rdm/responder/include/utils.h"
#include <cstdio>
#endif

namespace esphome::dmx {

ESPHOME_LOG_TAG(TAG, "dmx");

#ifdef ESPHOME_DMX_HAS_RDM
// Manufacturer-specific PID range for RX sensor channels.
static constexpr rdm_pid_t RDM_CHANNEL_PID_BASE = 0x8001;
static constexpr size_t RDM_MAX_CHANNELS = 104;

#if defined(USE_SENSOR) && defined(USE_NUMBER)
struct RdmAddressRange {
  uint16_t min;
  uint16_t max;
};

// Get the valid integer DMX address range supported by a Number entity.
static bool get_number_address_range(const number::Number *number_entity, RdmAddressRange &range) {
  if (number_entity == nullptr) {
    return false;
  }

  const float min_value = number_entity->traits.get_min_value();
  const float max_value = number_entity->traits.get_max_value();

  if (!std::isfinite(min_value) || !std::isfinite(max_value)) {
    return false;
  }

  const float min_address = std::max(1.0f, std::ceil(min_value));
  const float max_address = std::min(512.0f, std::floor(max_value));

  if (min_address > max_address) {
    return false;
  }

  range.min = static_cast<uint16_t>(min_address);
  range.max = static_cast<uint16_t>(max_address);
  return true;
}
#endif

// This handler is called for SET_COMMAND.
// GET uses the library's simple response handler.
static size_t dmx_dynamic_channel_set_handler(dmx_port_t dmx_num, const rdm_parameter_definition_t *definition,
                                              const rdm_header_t *header) {
  if (header == nullptr || definition == nullptr) {
    return 0;
  }

  if (header->pdl != sizeof(uint16_t)) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
  }

  uint16_t address = 0;
  const size_t read_size = rdm_read_pd(dmx_num, "w", &address, header->pdl);

  if (read_size != sizeof(address)) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_FORMAT_ERROR);
  }

  // Reject addresses outside the range advertised by this RDM parameter.
  if (address < definition->min_value || address > definition->max_value) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_DATA_OUT_OF_RANGE);
  }

  if (dmx_parameter_set(dmx_num, header->sub_device, header->pid, &address, sizeof(address)) != sizeof(address)) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_HARDWARE_FAULT);
  }

  return rdm_write_ack(dmx_num, header, nullptr, nullptr, 0);
}

static rdm_parameter_definition_t make_channel_definition(RdmChannelType type, const char *description,
                                                          uint16_t min_value, uint16_t max_value,
                                                          uint16_t default_value) {
  rdm_parameter_definition_t definition{};

  definition.pid_cc = type == RdmChannelType::RDM_CHANNEL_TYPE_DYNAMIC ? RDM_CC_GET_SET : RDM_CC_GET;
  definition.ds = RDM_DS_UNSIGNED_WORD;

  definition.get = {
      .request = {.format = nullptr},
      .response = {.format = "w"},
      .handler = rdm_simple_response_handler,
  };

  if (type == RdmChannelType::RDM_CHANNEL_TYPE_DYNAMIC) {
    definition.set = {
        .request = {.format = "w"},
        .response = {.format = nullptr},
        .handler = dmx_dynamic_channel_set_handler,
    };
  } else {
    definition.set = {
        .request = {.format = nullptr},
        .response = {.format = nullptr},
        .handler = nullptr,
    };
  }

  definition.pdl_size = sizeof(uint16_t);
  definition.max_value = max_value;
  definition.min_value = min_value;
  definition.default_value = default_value;
  definition.units = RDM_UNITS_NONE;
  definition.prefix = RDM_PREFIX_NONE;
  definition.description = description;

  return definition;
}

void DMXComponent::setup_rdm_() {
  const size_t registered_count = this->rdm_channels_.size();
  const size_t count = registered_count > RDM_MAX_CHANNELS ? RDM_MAX_CHANNELS : registered_count;

  if (registered_count > count) {
    ESP_LOGW(TAG, "RDM: limiting registered channels from %u to %u", static_cast<unsigned>(registered_count),
             static_cast<unsigned>(count));
  }

  // Build all descriptions first so their pointers remain stable.
  for (size_t i = 0; i < count; i++) {
    const auto &channel = this->rdm_channels_[i];

    this->rdm_descriptions_.push_back({});
    auto &description = this->rdm_descriptions_[i];

#ifdef USE_SENSOR
    if (channel.sensor_entity != nullptr) {
      char name_buf[ENTITY_NAME_BUF_SIZE];
      const StringRef name = channel.sensor_entity->get_name_to(name_buf);

      snprintf(description.data(), description.size(), "ESPHome RX sensor: %.*s", static_cast<int>(name.size()),
               name.c_str());
    } else
#endif
    {
      snprintf(description.data(), description.size(), "ESPHome RX channel %u", static_cast<unsigned>(i + 1));
    }

    description.back() = '\0';
  }

  // Create one parameter definition for every registered RX channel.
  for (size_t i = 0; i < count; i++) {
    const auto &channel = this->rdm_channels_[i];

    uint16_t min_value = 1;
    uint16_t max_value = 512;
    uint16_t default_value = 1;

#if defined(USE_SENSOR) && defined(USE_NUMBER)
    if (channel.type == RdmChannelType::RDM_CHANNEL_TYPE_DYNAMIC) {
      RdmAddressRange range{};

      if (get_number_address_range(channel.number_entity, range)) {
        min_value = range.min;
        max_value = range.max;
        default_value = std::clamp(channel.dmx_address, min_value, max_value);
      }
    }
#endif

    this->rdm_definitions_.push_back(
        make_channel_definition(channel.type, this->rdm_descriptions_[i].data(), min_value, max_value, default_value));
  }

  // Register all channels in their original sensor registration order.
  for (size_t i = 0; i < count; i++) {
    auto &channel = this->rdm_channels_[i];

    if (channel.dmx_address < 1 || channel.dmx_address > 512) {
      channel.dmx_address = 1;
    }

#if defined(USE_SENSOR) && defined(USE_NUMBER)
    if (channel.type == RdmChannelType::RDM_CHANNEL_TYPE_DYNAMIC) {
      RdmAddressRange range{};

      if (!get_number_address_range(channel.number_entity, range)) {
        ESP_LOGW(TAG, "RDM: skipping dynamic channel %u because its Number has no valid DMX address range",
                 static_cast<unsigned>(i + 1));
        continue;
      }

      // Keep the initial address inside the Number's supported range.
      channel.dmx_address = std::clamp(channel.dmx_address, range.min, range.max);
    }
#endif

    const rdm_pid_t pid = static_cast<rdm_pid_t>(RDM_CHANNEL_PID_BASE + i);

    const int parameter_type =
        channel.type == RdmChannelType::RDM_CHANNEL_TYPE_FIXED ? DMX_PARAMETER_TYPE_STATIC : DMX_PARAMETER_TYPE_DYNAMIC;

    if (!dmx_parameter_add(this->dmx_port_, RDM_SUB_DEVICE_ROOT, pid, parameter_type, &channel.dmx_address,
                           sizeof(channel.dmx_address))) {
      ESP_LOGW(TAG, "RDM: failed to add channel %u (PID 0x%04X)", static_cast<unsigned>(i + 1),
               static_cast<unsigned>(pid));
      continue;
    }

    if (!rdm_definition_set(this->dmx_port_, RDM_SUB_DEVICE_ROOT, pid, &this->rdm_definitions_[i])) {
      ESP_LOGW(TAG, "RDM: failed to define channel %u (PID 0x%04X)", static_cast<unsigned>(i + 1),
               static_cast<unsigned>(pid));
      continue;
    }

    ESP_LOGI(TAG, "RDM: channel %u registered, PID 0x%04X, DMX address %u, type %s", static_cast<unsigned>(i + 1),
             static_cast<unsigned>(pid), channel.dmx_address,
             channel.type == RdmChannelType::RDM_CHANNEL_TYPE_DYNAMIC ? LOG_STR_LITERAL("dynamic")
                                                                      : LOG_STR_LITERAL("fixed"));
  }

  // Synchronize any Number states that became available during setup.
  this->sync_numbers_to_rdm_();

  if (count == 0) {
    ESP_LOGD(TAG, "RDM enabled; no RX sensor channels registered");
  }
}

void DMXComponent::rx_task_(void *arg) {
  auto *component = static_cast<DMXComponent *>(arg);

  while (true) {
    dmx_packet_t packet{};

    const size_t received_size = dmx_receive_num(component->dmx_port_, &packet, DMX_PACKET_SIZE, portMAX_DELAY);

    if (received_size == 0) {
      continue;
    }

    if (packet.is_rdm) {
      rdm_send_response(component->dmx_port_);
      component->rdm_update_pending_.store(true, std::memory_order_release);
      continue;
    }

    if ((packet.err != DMX_OK && packet.err != DMX_ERR_NOT_ENOUGH_SLOTS) || packet.sc != 0x00) {
      continue;
    }

    const size_t packet_size = packet.size;
    if (packet_size == 0 || packet_size > DMX_PACKET_SIZE) {
      continue;
    }

    RxPacket rx_packet{};
    rx_packet.size = packet_size;

    const size_t bytes_read = dmx_read(component->dmx_port_, rx_packet.data, packet_size);
    if (bytes_read != packet_size) {
      continue;
    }

    if (component->rx_queue_ != nullptr) {
      xQueueOverwrite(component->rx_queue_, &rx_packet);
    }
  }
}

void DMXComponent::sync_rdm_to_numbers_() {
#if defined(USE_SENSOR) && defined(USE_NUMBER)
  const size_t count = this->rdm_channels_.size() > RDM_MAX_CHANNELS ? RDM_MAX_CHANNELS : this->rdm_channels_.size();

  for (size_t i = 0; i < count; i++) {
    auto &channel = this->rdm_channels_[i];

    if (channel.type != RdmChannelType::RDM_CHANNEL_TYPE_DYNAMIC || channel.number_entity == nullptr) {
      continue;
    }

    RdmAddressRange range{};
    if (!get_number_address_range(channel.number_entity, range)) {
      continue;
    }

    const rdm_pid_t pid = static_cast<rdm_pid_t>(RDM_CHANNEL_PID_BASE + i);
    uint16_t address = 0;

    if (dmx_parameter_copy(this->dmx_port_, RDM_SUB_DEVICE_ROOT, pid, &address, sizeof(address)) != sizeof(address)) {
      continue;
    }

    // Do not pass an address to NumberCall that its traits do not allow.
    if (address < range.min || address > range.max || channel.dmx_address == address) {
      continue;
    }

    // Remember the requested address until the Number entity confirms it.
    channel.pending_rdm_address = address;
    channel.rdm_confirmation_pending = true;
    channel.rdm_confirmation_started = millis();

    channel.number_entity->make_call().set_value(address).perform();
    channel.dmx_address = address;
  }
#endif
}

void DMXComponent::sync_numbers_to_rdm_() {
#if defined(USE_SENSOR) && defined(USE_NUMBER)
  const size_t count = this->rdm_channels_.size() > RDM_MAX_CHANNELS ? RDM_MAX_CHANNELS : this->rdm_channels_.size();

  for (size_t i = 0; i < count; i++) {
    auto &channel = this->rdm_channels_[i];

    if (channel.type != RdmChannelType::RDM_CHANNEL_TYPE_DYNAMIC || channel.number_entity == nullptr) {
      continue;
    }

    RdmAddressRange range{};
    if (!get_number_address_range(channel.number_entity, range)) {
      continue;
    }

    const float state = channel.number_entity->state;
    if (!std::isfinite(state) || state < range.min || state > range.max || std::floor(state) != state) {
      continue;
    }

    const uint16_t address = static_cast<uint16_t>(state);

    // Record the initial Number state without treating it as a user change.
    if (!channel.number_state_initialized) {
      channel.last_number_address = address;
      channel.number_state_initialized = true;
      continue;
    }

    // Only propagate actual Number state changes to RDM.
    if (channel.last_number_address == address) {
      continue;
    }

    channel.last_number_address = address;

    // An RDM SET is pending until the Number reports the requested value.
    // Do not write its previous (or intermediate) state back to RDM.
    if (channel.rdm_confirmation_pending) {
      if (address == channel.pending_rdm_address) {
        channel.rdm_confirmation_pending = false;
      } else if (millis() - channel.rdm_confirmation_started >= 2000) {
        // The Number did not confirm the RDM address in time.
        channel.rdm_confirmation_pending = false;
      } else {
        continue;
      }
    }

    if (channel.dmx_address == address) {
      continue;
    }

    const rdm_pid_t pid = static_cast<rdm_pid_t>(RDM_CHANNEL_PID_BASE + i);
    if (dmx_parameter_set(this->dmx_port_, RDM_SUB_DEVICE_ROOT, pid, &address, sizeof(address)) == sizeof(address)) {
      channel.dmx_address = address;
    }
  }
#endif  // USE_SENSOR && USE_NUMBER
}
#endif  // ESPHOME_DMX_HAS_RDM

void DMXComponent::setup() {
  this->dmx_port_ = static_cast<dmx_port_t>(this->uart_num_);

  this->rx_data_[0] = 0;
  this->tx_data_[0] = 0;

#ifdef USE_ESP32
  if (this->uart_num_ < 0 || this->uart_num_ >= SOC_UART_NUM) {
    ESP_LOGE(TAG, "Invalid UART number %d; available UARTs are 0-%d", this->uart_num_, SOC_UART_NUM - 1);
    this->mark_failed();
    return;
  }

  if (uart_is_driver_installed(static_cast<uart_port_t>(this->uart_num_))) {
    ESP_LOGE(TAG, "UART%d is already in use. Check logger and UART configuration.", this->uart_num_);
    this->mark_failed();
    return;
  }
#endif

  dmx_config_t config = DMX_CONFIG_DEFAULT;

#ifdef ESPHOME_DMX_HAS_RDM
  if (this->mode_ == DMXMode::DMX_MODE_RX && this->rdm_enabled_) {
    const size_t rdm_count =
        this->rdm_channels_.size() > RDM_MAX_CHANNELS ? RDM_MAX_CHANNELS : this->rdm_channels_.size();
    config.root_device_parameter_count = static_cast<uint32_t>(32 + rdm_count);

    config.product_category = RDM_PRODUCT_CATEGORY_DATA;
  }
#endif

  if (!dmx_driver_install(this->dmx_port_, &config, nullptr, 0)) {
    ESP_LOGE(TAG, "Failed to install DMX driver on UART%d", this->uart_num_);
    this->mark_failed();
    return;
  }

  if (!dmx_set_pin(this->dmx_port_, this->tx_pin_, this->rx_pin_, this->rts_pin_)) {
    ESP_LOGE(TAG, "Failed to configure DMX pins on UART%d", this->uart_num_);
    dmx_driver_delete(this->dmx_port_);
    this->mark_failed();
    return;
  }

  ESP_LOGI(TAG, "DMX started on UART%d (TX=%d RX=%d RTS=%d)", this->uart_num_, this->tx_pin_, this->rx_pin_,
           this->rts_pin_);

  if (this->mode_ == DMXMode::DMX_MODE_RX) {
    this->last_rx_ms_ = App.get_loop_component_start_time();
    this->rx_timeout_triggered_ = false;
  }

#ifdef ESPHOME_DMX_HAS_RDM
  if (this->mode_ == DMXMode::DMX_MODE_RX && this->rdm_enabled_) {
    this->setup_rdm_();

    // Create a queue for received DMX packets.
    this->rx_queue_ = xQueueCreate(1, sizeof(RxPacket));
    if (this->rx_queue_ == nullptr) {
      ESP_LOGE(TAG, "Failed to create DMX RX queue");
      dmx_driver_delete(this->dmx_port_);
      this->mark_failed();
      return;
    }

    // Start a dedicated task to handle DMX and RDM reception.
    if (xTaskCreate(rx_task_, "dmx_rx", 4096, this, tskIDLE_PRIORITY + 2, &this->rx_task_handle_) != pdPASS) {
      ESP_LOGE(TAG, "Failed to create DMX RX task");
      vQueueDelete(this->rx_queue_);
      this->rx_queue_ = nullptr;
      dmx_driver_delete(this->dmx_port_);
      this->mark_failed();
      return;
    }
  }
#endif

  // Automatically enable DMX transmission in TX mode.
  if (this->mode_ == DMXMode::DMX_MODE_TX) {
    ESP_LOGI(TAG, "DMX transmitter enabled");
  }

#ifdef USE_NUMBER
  // Publish the initial state of all TX Number entities.
  // This ensures that Home Assistant receives a known value
  // immediately after the DMX component has been initialized.
  for (auto &entry : this->tx_numbers_) {
    if (entry.number == nullptr) {
      continue;
    }

    if (entry.channel < 1 || entry.channel > 512) {
      ESP_LOGW(TAG, "Ignoring TX Number registered for invalid channel %u", static_cast<unsigned>(entry.channel));
      continue;
    }

    entry.number->publish_state(static_cast<float>(this->get_tx_channel(entry.channel)));
  }
#endif
}

void DMXComponent::loop() {
  const uint32_t now = App.get_loop_component_start_time();

  // RX mode: receive DMX.
  if (this->mode_ == DMXMode::DMX_MODE_RX) {
#ifdef ESPHOME_DMX_HAS_RDM
    if (this->rdm_enabled_) {
      // RDM RX task handles the UART. Process queued DMX packets here.
      RxPacket rx_packet{};

      if (this->rx_queue_ != nullptr && xQueueReceive(this->rx_queue_, &rx_packet, 0) == pdTRUE) {
        if (rx_packet.size > 0 && rx_packet.size <= DMX_PACKET_SIZE) {
          memcpy(this->rx_data_, rx_packet.data, rx_packet.size);

          // Mark all channels present in this DMX frame as received.
          // The start code at index 0 is not a DMX channel.
          for (size_t channel = 1; channel < rx_packet.size; channel++) {
            this->received_channels_.set(channel);
          }

          this->last_rx_ms_ = now;
          this->rx_timeout_triggered_ = false;

#ifdef USE_SENSOR
          this->publish_inputs_(rx_packet.size);
#endif
        }
      }

      // Apply RDM address changes received from the controller.
      if (this->rdm_update_pending_.exchange(false, std::memory_order_acq_rel)) {
        this->sync_rdm_to_numbers_();
      }

      // Apply changes made through ESPHome Number entities.
      this->sync_numbers_to_rdm_();
    } else
#endif
    {
      // Standard RX mode: receive DMX directly in the ESPHome loop.
      dmx_packet_t packet{};

      const size_t received_size = dmx_receive_num(this->dmx_port_, &packet, DMX_PACKET_SIZE, 1);

      if (received_size > 0 && !packet.is_rdm) {
        // Handle normal DMX packets, including shorter-than-expected frames.
        if ((packet.err == DMX_OK || packet.err == DMX_ERR_NOT_ENOUGH_SLOTS) && packet.sc == 0x00) {
          const size_t packet_size = packet.size;

          if (packet_size == 0 || packet_size > DMX_PACKET_SIZE) {
            ESP_LOGW(TAG, "Ignoring invalid DMX packet size (%u bytes)", static_cast<unsigned>(packet_size));
          } else {
            const size_t bytes_read = dmx_read(this->dmx_port_, this->rx_data_, packet_size);

            if (bytes_read == packet_size) {
              this->last_rx_ms_ = now;
              this->rx_timeout_triggered_ = false;

              // Mark all channels present in this DMX frame as received.
              // The start code at index 0 is not a DMX channel.
              for (size_t channel = 1; channel < packet_size; channel++) {
                this->received_channels_.set(channel);
              }

#ifdef USE_SENSOR
              this->publish_inputs_(packet_size);
#endif
            } else {
              ESP_LOGW(TAG, "Incomplete DMX read: expected %u bytes, received %u", static_cast<unsigned>(packet_size),
                       static_cast<unsigned>(bytes_read));
            }
          }
        } else if (packet.err != DMX_OK && packet.err != DMX_ERR_NOT_ENOUGH_SLOTS) {
          ESP_LOGW(TAG, "DMX error: %d", packet.err);
        }
      }
    }

    // Only check timeout when explicitly configured. Timeout handling applies to both standard RX and RDM RX.
    if (this->timeout_ms_ > 0 && !this->rx_timeout_triggered_ && now - this->last_rx_ms_ >= this->timeout_ms_) {
      this->rx_timeout_triggered_ = true;
      this->publish_timeout_();
    }

    return;
  }

  // TX mode: ESPHome is the DMX controller.
  if (this->mode_ == DMXMode::DMX_MODE_TX) {
    if (now - this->last_tx_ms_ >= this->tx_interval_ms_) {
      this->send_universe_();
    }
  }
}

#if defined(USE_SENSOR) && defined(USE_NUMBER)
void DMXComponent::publish_dynamic_sensor_(DynamicChannelSensor &ds, size_t received_size) {
  auto no_channel = [&ds]() {
    if (!std::isnan(ds.sensor->state)) {
      ds.sensor->publish_state(NAN);
    }
  };

  if (ds.channel_number == nullptr || !ds.channel_number->has_state()) {
    ds.last_channel = 0;
    no_channel();
    return;
  }

  const float channel_value = ds.channel_number->state;

  if (!std::isfinite(channel_value) || channel_value < 1.0f || channel_value > 512.0f) {
    ds.last_channel = 0;
    no_channel();
    return;
  }

  const uint16_t channel = static_cast<uint16_t>(channel_value);

  if (static_cast<float>(channel) != channel_value) {
    ds.last_channel = 0;
    no_channel();
    return;
  }

  const bool channel_changed = channel != ds.last_channel;
  ds.last_channel = channel;

  // Do not publish cached data after a DMX timeout.
  if (this->rx_timeout_triggered_) {
    if (!ds.sensor->has_state() || ds.sensor->get_raw_state() != -1.0f) {
      ds.sensor->publish_state(-1);
    }
    return;
  }

  // A newly selected channel can use its cached value, even if
  // it is not present in the current short DMX frame.
  if (channel_changed && !this->received_channels_.test(channel)) {
    no_channel();
    return;
  }

  // If this is the same channel and it is missing from the current
  // short frame, keep the previously published value.
  if (!channel_changed && channel >= received_size) {
    return;
  }

  const float value = static_cast<float>(this->rx_data_[channel]);
  if (!ds.sensor->has_state() || ds.sensor->get_raw_state() != value) {
    ds.sensor->publish_state(value);
  }
}
#endif  // USE_SENSOR && USE_NUMBER

#ifdef USE_SENSOR
void DMXComponent::publish_inputs_(size_t received_size) {
  // Fixed RX channels.
  for (auto &cs : this->static_sensors_) {
    if (cs.channel < 1 || cs.channel > 512) {
      continue;
    }

    // Keep the last received value if the channel is missing
    // from a short DMX frame.
    if (cs.channel >= received_size) {
      continue;
    }

    const float value = static_cast<float>(this->rx_data_[cs.channel]);
    if (!cs.sensor->has_state() || cs.sensor->get_raw_state() != value) {
      cs.sensor->publish_state(value);
    }
  }

#ifdef USE_NUMBER
  // Dynamic RX channels.
  for (auto &ds : this->dynamic_sensors_) {
    auto no_channel = [&ds]() {
      if (!std::isnan(ds.sensor->state)) {
        ds.sensor->publish_state(NAN);
      }
    };

    if (ds.channel_number == nullptr || !ds.channel_number->has_state()) {
      ds.last_channel = 0;
      no_channel();
      continue;
    }

    const float channel_value = ds.channel_number->state;

    if (!std::isfinite(channel_value) || channel_value < 1.0f || channel_value > 512.0f) {
      ds.last_channel = 0;
      no_channel();
      continue;
    }

    const uint16_t channel = static_cast<uint16_t>(channel_value);

    if (static_cast<float>(channel) != channel_value) {
      ds.last_channel = 0;
      no_channel();
      continue;
    }

    // Detect a change in the selected channel.
    if (channel != ds.last_channel) {
      ds.last_channel = channel;

      // The selected channel has never been received.
      if (!this->received_channels_.test(channel)) {
        no_channel();
        continue;
      }

      // The channel was received previously.
      // Use its last value from the RX buffer, even if it is
      // not present in the current short DMX frame.
      const float value = static_cast<float>(this->rx_data_[channel]);
      if (!ds.sensor->has_state() || ds.sensor->get_raw_state() != value) {
        ds.sensor->publish_state(value);
      }
      continue;
    }

    // Same channel as before, but missing from this short frame.
    // Keep the last published value.
    if (channel >= received_size) {
      continue;
    }

    const float value = static_cast<float>(this->rx_data_[channel]);
    if (!ds.sensor->has_state() || ds.sensor->get_raw_state() != value) {
      ds.sensor->publish_state(value);
    }
  }
#endif  // USE_NUMBER
}
#endif  // USE_SENSOR

void DMXComponent::publish_timeout_() {
  // On timeout, sensors publish -1 to indicate loss of DMX signal.
  // Valid DMX channel values are 0..255.
#ifdef USE_SENSOR
  for (auto &cs : this->static_sensors_) {
    cs.sensor->publish_state(-1);
  }

#ifdef USE_NUMBER
  for (auto &ds : this->dynamic_sensors_) {
    ds.sensor->publish_state(-1);
  }
#endif
#endif

  ESP_LOGW(TAG, "DMX input timeout");
}

void DMXComponent::send_universe_() {
  // Don't overwrite the driver buffer while a frame is still going out.
  if (!dmx_wait_sent(this->dmx_port_, 0)) {
    return;
  }

  const size_t written = dmx_write(this->dmx_port_, this->tx_data_, DMX_PACKET_SIZE);

  if (written != DMX_PACKET_SIZE) {
    ESP_LOGW(TAG, "DMX write incomplete: %u / %u", static_cast<unsigned>(written),
             static_cast<unsigned>(DMX_PACKET_SIZE));
    return;
  }

  const size_t sent = dmx_send_num(this->dmx_port_, DMX_PACKET_SIZE);

  if (sent != DMX_PACKET_SIZE) {
    ESP_LOGW(TAG, "DMX send incomplete: %u / %u", static_cast<unsigned>(sent), static_cast<unsigned>(DMX_PACKET_SIZE));
    return;
  }

  this->last_tx_ms_ = App.get_loop_component_start_time();
}

uint8_t DMXComponent::get_rx_channel(uint16_t channel) const {
  if (channel < 1 || channel > 512) {
    return 0;
  }

  return this->rx_data_[channel];
}

uint8_t DMXComponent::get_tx_channel(uint16_t channel) const {
  if (channel < 1 || channel > 512) {
    return 0;
  }

  return this->tx_data_[channel];
}

void DMXComponent::set_slot(uint16_t channel, uint8_t value) { this->set_slots(channel, &value, 1); }

void DMXComponent::set_slot_level(uint16_t channel, float level) {
  if (std::isnan(level) || level < 0.0f) {
    level = 0.0f;
  } else if (level > 1.0f) {
    level = 1.0f;
  }

  this->set_slot(channel, static_cast<uint8_t>(std::lroundf(level * 255.0f)));
}

void DMXComponent::set_slots(uint16_t first_channel, const uint8_t *values, size_t count) {
  if (values == nullptr || count == 0 || first_channel < 1 || first_channel > 512) {
    return;
  }

  // Avoid writing beyond channel 512.
  // Invalid ranges are ignored as a whole.
  if (count > (513U - static_cast<size_t>(first_channel))) {
    return;
  }

  for (size_t i = 0; i < count; i++) {
    const size_t index = static_cast<size_t>(first_channel) + i;
    this->tx_data_[index] = values[i];
  }
}

void DMXComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "DMX Hub:");
  ESP_LOGCONFIG(TAG, "  UART: %d", this->uart_num_);
  ESP_LOGCONFIG(TAG, "  Mode: %s", this->mode_ == DMXMode::DMX_MODE_RX ? LOG_STR_LITERAL("RX") : LOG_STR_LITERAL("TX"));
  ESP_LOGCONFIG(TAG, "  TX Pin: GPIO%d", this->tx_pin_);
  ESP_LOGCONFIG(TAG, "  RX Pin: GPIO%d", this->rx_pin_);

  if (this->rts_pin_ >= 0) {
    ESP_LOGCONFIG(TAG, "  RTS Pin: GPIO%d", this->rts_pin_);
  }

  if (this->timeout_ms_ > 0) {
    ESP_LOGCONFIG(TAG, "  Timeout: %u ms", static_cast<unsigned>(this->timeout_ms_));
  }

  if (this->mode_ == DMXMode::DMX_MODE_TX) {
    ESP_LOGCONFIG(TAG, "  TX interval: %u ms", static_cast<unsigned>(this->tx_interval_ms_));
  }
#ifdef ESPHOME_DMX_HAS_RDM
  if (this->mode_ == DMXMode::DMX_MODE_RX) {
    ESP_LOGCONFIG(TAG, "  RDM: %s", this->rdm_enabled_ ? LOG_STR_LITERAL("enabled") : LOG_STR_LITERAL("disabled"));

    if (this->rdm_enabled_) {
      ESP_LOGCONFIG(TAG, "  RDM channels: %u", static_cast<unsigned>(this->rdm_channels_.size()));
    }
  }
#endif
}

}  // namespace esphome::dmx
