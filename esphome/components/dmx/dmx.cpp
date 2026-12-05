
#include "dmx.h"
#include "esphome/core/log.h"
#include "esphome/core/application.h"

#include <algorithm>
#include <cmath>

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
static constexpr uint8_t RDM_REGISTRATION_PARAMETER_ADDED = 1U << 0;
static constexpr uint8_t RDM_REGISTRATION_DEFINITION_REGISTERED = 1U << 1;
static constexpr uint8_t RDM_REGISTRATION_PARAMETER_ADD_ERROR_LOGGED = 1U << 2;
static constexpr uint8_t RDM_REGISTRATION_DEFINITION_SET_ERROR_LOGGED = 1U << 3;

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

  // This component does not support RDM sub-devices.
  // Do not pass RDM_SUB_DEVICE_ALL to dmx_parameter_set().
  if (header->sub_device == RDM_SUB_DEVICE_ALL) {
    return rdm_write_nack_reason(dmx_num, header, RDM_NR_SUB_DEVICE_OUT_OF_RANGE);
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

  this->register_rdm_channels_();

  // Synchronize any Number states that became available during setup.
  this->sync_numbers_to_rdm_();

  if (count == 0) {
    ESP_LOGD(TAG, "RDM enabled; no RX sensor channels registered");
  }
}

void DMXComponent::register_rdm_channels_() {
  const size_t registered_count = this->rdm_channels_.size();
  const size_t count = registered_count > RDM_MAX_CHANNELS ? RDM_MAX_CHANNELS : registered_count;

  for (size_t i = 0; i < count; i++) {
    auto &channel = this->rdm_channels_[i];
    if ((channel.rdm_registration_flags & RDM_REGISTRATION_DEFINITION_REGISTERED) != 0) {
      continue;
    }

    if (channel.dmx_address < 1 || channel.dmx_address > 512) {
      channel.dmx_address = 1;
    }

#if defined(USE_SENSOR) && defined(USE_NUMBER)
    if (channel.type == RdmChannelType::RDM_CHANNEL_TYPE_DYNAMIC) {
      RdmAddressRange range{};
      if (!get_number_address_range(channel.number_entity, range)) {
        continue;
      }

      channel.dmx_address = std::clamp(channel.dmx_address, range.min, range.max);
      auto &definition = this->rdm_definitions_[i];
      definition.min_value = range.min;
      definition.max_value = range.max;
      definition.default_value = channel.dmx_address;
    }
#endif

    const rdm_pid_t pid = static_cast<rdm_pid_t>(RDM_CHANNEL_PID_BASE + i);
    const int parameter_type =
        channel.type == RdmChannelType::RDM_CHANNEL_TYPE_FIXED ? DMX_PARAMETER_TYPE_STATIC : DMX_PARAMETER_TYPE_DYNAMIC;
    const char *channel_type = channel.type == RdmChannelType::RDM_CHANNEL_TYPE_DYNAMIC ? LOG_STR_LITERAL("dynamic")
                                                                                        : LOG_STR_LITERAL("fixed");

    if ((channel.rdm_registration_flags & RDM_REGISTRATION_PARAMETER_ADDED) == 0) {
      if (!dmx_parameter_add(this->dmx_port_, RDM_SUB_DEVICE_ROOT, pid, parameter_type, &channel.dmx_address,
                             sizeof(channel.dmx_address))) {
        if ((channel.rdm_registration_flags & RDM_REGISTRATION_PARAMETER_ADD_ERROR_LOGGED) == 0) {
          ESP_LOGW(TAG, "RDM: failed to add %s channel %u (PID 0x%04X)", channel_type, static_cast<unsigned>(i + 1),
                   static_cast<unsigned>(pid));
          channel.rdm_registration_flags |= RDM_REGISTRATION_PARAMETER_ADD_ERROR_LOGGED;
        }
        continue;
      }

      channel.rdm_registration_flags |= RDM_REGISTRATION_PARAMETER_ADDED;
    }

    if ((channel.rdm_registration_flags & RDM_REGISTRATION_PARAMETER_ADD_ERROR_LOGGED) != 0) {
      ESP_LOGI(TAG, "RDM: parameter registration recovered for %s channel %u", channel_type,
               static_cast<unsigned>(i + 1));
      channel.rdm_registration_flags &= ~RDM_REGISTRATION_PARAMETER_ADD_ERROR_LOGGED;
    }

    if (!rdm_definition_set(this->dmx_port_, RDM_SUB_DEVICE_ROOT, pid, &this->rdm_definitions_[i])) {
      if ((channel.rdm_registration_flags & RDM_REGISTRATION_DEFINITION_SET_ERROR_LOGGED) == 0) {
        ESP_LOGW(TAG, "RDM: failed to define %s channel %u (PID 0x%04X)", channel_type, static_cast<unsigned>(i + 1),
                 static_cast<unsigned>(pid));
        channel.rdm_registration_flags |= RDM_REGISTRATION_DEFINITION_SET_ERROR_LOGGED;
      }
      continue;
    }

    channel.rdm_registration_flags |= RDM_REGISTRATION_DEFINITION_REGISTERED;
    if ((channel.rdm_registration_flags & RDM_REGISTRATION_DEFINITION_SET_ERROR_LOGGED) != 0) {
      ESP_LOGI(TAG, "RDM: definition registration recovered for %s channel %u", channel_type,
               static_cast<unsigned>(i + 1));
      channel.rdm_registration_flags &= ~RDM_REGISTRATION_DEFINITION_SET_ERROR_LOGGED;
    }

    ESP_LOGI(TAG, "RDM: channel %u registered, PID 0x%04X, DMX address %u, type %s", static_cast<unsigned>(i + 1),
             static_cast<unsigned>(pid), channel.dmx_address, channel_type);
  }
}

#endif  // ESPHOME_DMX_HAS_RDM

#ifdef ESPHOME_DMX_HAS_RX_TASK
static constexpr uint32_t RX_SHORT_FRAME_RELEARN_FRAMES = 16;

void DMXComponent::mark_rx_frame_received_() {
#if CONFIG_FREERTOS_HZ == 1000
  this->rx_last_frame_ms_.store(static_cast<uint32_t>(xTaskGetTickCount()), std::memory_order_release);
#else
  this->rx_last_frame_ms_.store(millis(), std::memory_order_release);
#endif
  this->rx_frame_pending_.store(true, std::memory_order_release);
}

void DMXComponent::rx_task_(void *arg) {
  auto *component = static_cast<DMXComponent *>(arg);
  bool receive_error_logged = false;
  bool short_frames = false;
  uint32_t short_frame_count = 0;

  while (true) {
    dmx_packet_t packet{};

    const bool full_frame_probe = !short_frames || short_frame_count >= RX_SHORT_FRAME_RELEARN_FRAMES - 1;
    const size_t received_size = full_frame_probe
                                     ? dmx_receive_num(component->dmx_port_, &packet, DMX_PACKET_SIZE, portMAX_DELAY)
                                     : dmx_receive(component->dmx_port_, &packet, portMAX_DELAY);

    if (received_size == 0) {
      if (packet.err == DMX_ERR_NOT_ENOUGH_SLOTS) {
        if (short_frames && !full_frame_probe) {
          short_frame_count++;
        } else {
          short_frame_count = 0;
        }
        short_frames = true;
        // The dependency resets its receive head before returning this detection frame.
        // Its payload is lost, but the received DMX traffic must still reset the timeout.
        component->mark_rx_frame_received_();
        App.wake_loop_threadsafe();
        continue;
      }

      if (!receive_error_logged) {
        ESP_LOGW(TAG, "DMX receive timed out or failed");
        receive_error_logged = true;
      }
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }

    if (receive_error_logged) {
      ESP_LOGI(TAG, "DMX reception recovered");
      receive_error_logged = false;
    }

    if (packet.is_rdm) {
#ifdef ESPHOME_DMX_HAS_RDM
      // Protect RDM parameter updates from concurrent access by the main loop.
      if (component->rdm_enabled_ && xSemaphoreTake(component->rdm_mutex_, portMAX_DELAY) == pdTRUE) {
        rdm_send_response(component->dmx_port_);
        component->rdm_update_pending_.store(true, std::memory_order_release);
        xSemaphoreGive(component->rdm_mutex_);
        App.wake_loop_threadsafe();
      }
#endif
      continue;
    }

    if (packet.err != DMX_OK && packet.err != DMX_ERR_NOT_ENOUGH_SLOTS) {
      ESP_LOGW(TAG, "DMX error: %d", packet.err);
      continue;
    }

    if (packet.sc != 0x00) {
      continue;
    }

    const size_t packet_size = packet.size;
    if (packet_size == 0 || packet_size > DMX_PACKET_SIZE) {
      ESP_LOGW(TAG, "Ignoring invalid DMX packet size (%u bytes)", static_cast<unsigned>(packet_size));
      continue;
    }

    RxPacket rx_packet{};
    rx_packet.size = packet_size;

    const size_t bytes_read = dmx_read(component->dmx_port_, rx_packet.data, packet_size);
    if (bytes_read != packet_size) {
      ESP_LOGW(TAG, "Incomplete DMX read: expected %u bytes, received %u", static_cast<unsigned>(packet_size),
               static_cast<unsigned>(bytes_read));
      continue;
    }

    if (packet_size == DMX_PACKET_SIZE) {
      short_frames = false;
      short_frame_count = 0;
    } else {
      short_frames = true;
      short_frame_count = full_frame_probe ? 0 : short_frame_count + 1;
    }

    // A valid DMX frame counts as received traffic, even if it contains
    // only the start code and no channel slots.
    component->mark_rx_frame_received_();

    if (xSemaphoreTake(component->rx_cache_mutex_, portMAX_DELAY) == pdTRUE) {
      for (size_t channel = 1; channel < rx_packet.size; channel++) {
        component->rx_cache_data_[channel] = rx_packet.data[channel];
        component->rx_pending_channels_.set(channel);
      }

      xSemaphoreGive(component->rx_cache_mutex_);
    } else {
      ESP_LOGE(TAG, "Failed to lock RX cache mutex");
    }

    // Wake the loop for both frames with slots and frames without slots.
    App.wake_loop_threadsafe();
  }
}
#endif  // ESPHOME_DMX_HAS_RX_TASK

#ifdef ESPHOME_DMX_HAS_RDM

void DMXComponent::sync_rdm_to_numbers_() {
#if defined(USE_SENSOR) && defined(USE_NUMBER)
  const uint32_t now = App.get_loop_component_start_time();
  const size_t count = this->rdm_channels_.size() > RDM_MAX_CHANNELS ? RDM_MAX_CHANNELS : this->rdm_channels_.size();

  for (size_t i = 0; i < count; i++) {
    auto &channel = this->rdm_channels_[i];

    if (channel.type != RdmChannelType::RDM_CHANNEL_TYPE_DYNAMIC || channel.number_entity == nullptr) {
      continue;
    }
    if ((channel.rdm_registration_flags & RDM_REGISTRATION_DEFINITION_REGISTERED) == 0) {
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
    channel.pending_number_address = 0;
    channel.pending_number_address_valid = false;
    if (channel.number_entity->has_state()) {
      const float number_state = channel.number_entity->state;
      if (std::isfinite(number_state) && number_state >= range.min && number_state <= range.max &&
          std::floor(number_state) == number_state) {
        channel.pending_number_address = static_cast<uint16_t>(number_state);
        channel.pending_number_address_valid = true;
      }
    }
    channel.rdm_confirmation_pending = true;
    channel.rdm_confirmation_started = now;

    channel.number_entity->make_call().set_value(address).perform();
    channel.dmx_address = address;
  }
#endif
}

void DMXComponent::sync_numbers_to_rdm_() {
#if defined(USE_SENSOR) && defined(USE_NUMBER)
  const uint32_t now = App.get_loop_component_start_time();
  const size_t count = this->rdm_channels_.size() > RDM_MAX_CHANNELS ? RDM_MAX_CHANNELS : this->rdm_channels_.size();

  for (size_t i = 0; i < count; i++) {
    auto &channel = this->rdm_channels_[i];

    if (channel.type != RdmChannelType::RDM_CHANNEL_TYPE_DYNAMIC || channel.number_entity == nullptr) {
      continue;
    }
    if ((channel.rdm_registration_flags & RDM_REGISTRATION_DEFINITION_REGISTERED) == 0) {
      continue;
    }

    RdmAddressRange range{};
    if (!get_number_address_range(channel.number_entity, range)) {
      continue;
    }

    const rdm_pid_t pid = static_cast<rdm_pid_t>(RDM_CHANNEL_PID_BASE + i);

    const float state = channel.number_entity->state;
    const bool number_state_valid =
        std::isfinite(state) && state >= range.min && state <= range.max && std::floor(state) == state;
    uint16_t address = number_state_valid ? static_cast<uint16_t>(state) : 0;

    // An RDM SET is pending until the Number reports the requested address.
    // Do not overwrite the pending RDM address with an old or intermediate Number state.
    if (channel.rdm_confirmation_pending) {
      if (number_state_valid && address == channel.pending_rdm_address) {
        // The Number confirmed the RDM address.
        channel.rdm_confirmation_pending = false;
        channel.pending_number_address = 0;
        channel.pending_number_address_valid = false;
      } else if (now - channel.rdm_confirmation_started >= 2000) {
        // Keep the accepted RDM address when the Number still has its previous value.
        const bool number_unchanged =
            number_state_valid && channel.pending_number_address_valid && address == channel.pending_number_address;
        if (!number_state_valid || number_unchanged) {
          address = channel.pending_rdm_address;
          channel.number_entity->publish_state(address);
          channel.dmx_address = address;
          channel.number_state_initialized = true;
          channel.last_number_address = address;
          channel.rdm_confirmation_pending = false;
          channel.pending_number_address = 0;
          channel.pending_number_address_valid = false;
          continue;
        }

        // A different Number value arrived while the RDM update was pending.
        channel.rdm_confirmation_pending = false;
        channel.pending_number_address = 0;
        channel.pending_number_address_valid = false;
      } else {
        continue;
      }
    }

    if (!number_state_valid) {
      continue;
    }

    const bool number_state_changed = !channel.number_state_initialized || channel.last_number_address != address;
    if (!channel.rdm_confirmation_pending && !number_state_changed) {
      // No Number state change and no pending confirmation to process.
      continue;
    }

    uint16_t rdm_address = 0;
    if (dmx_parameter_copy(this->dmx_port_, RDM_SUB_DEVICE_ROOT, pid, &rdm_address, sizeof(rdm_address)) !=
        sizeof(rdm_address)) {
      continue;
    }

    // Only commit Number state after the RDM value matches or its write succeeds.
    if (rdm_address != address &&
        dmx_parameter_set(this->dmx_port_, RDM_SUB_DEVICE_ROOT, pid, &address, sizeof(address)) != sizeof(address)) {
      continue;
    }

    channel.dmx_address = address;
    channel.number_state_initialized = true;
    channel.last_number_address = address;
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
#ifdef ESPHOME_DMX_HAS_RX_TASK
    this->rx_last_frame_ms_.store(this->last_rx_ms_, std::memory_order_relaxed);
#endif
  }

#ifdef ESPHOME_DMX_HAS_RX_TASK
  if (this->mode_ == DMXMode::DMX_MODE_RX) {
    // Create a mutex to protect the received DMX cache.
    this->rx_cache_mutex_ = xSemaphoreCreateMutex();
    if (this->rx_cache_mutex_ == nullptr) {
      ESP_LOGE(TAG, "Failed to create RX cache mutex");
      dmx_driver_delete(this->dmx_port_);
      this->mark_failed();
      return;
    }

#ifdef ESPHOME_DMX_HAS_RDM
    if (this->rdm_enabled_) {
      // Create a mutex to protect RDM parameter synchronization.
      this->rdm_mutex_ = xSemaphoreCreateMutex();
      if (this->rdm_mutex_ == nullptr) {
        ESP_LOGE(TAG, "Failed to create RDM mutex");
        vSemaphoreDelete(this->rx_cache_mutex_);
        this->rx_cache_mutex_ = nullptr;
        dmx_driver_delete(this->dmx_port_);
        this->mark_failed();
        return;
      }

      this->setup_rdm_();
    }
#endif

    // The RX task owns the UART receive path whether or not RDM is enabled.
    if (xTaskCreate(rx_task_, "dmx_rx", 4096, this, tskIDLE_PRIORITY + 2, &this->rx_task_handle_) != pdPASS) {
      ESP_LOGE(TAG, "Failed to create DMX RX task");
      vSemaphoreDelete(this->rx_cache_mutex_);
      this->rx_cache_mutex_ = nullptr;
#ifdef ESPHOME_DMX_HAS_RDM
      if (this->rdm_mutex_ != nullptr) {
        vSemaphoreDelete(this->rdm_mutex_);
        this->rdm_mutex_ = nullptr;
      }
#endif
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
    bool new_frame = false;
#ifdef ESPHOME_DMX_HAS_RX_TASK
    // The RX task handles the UART. Process accumulated DMX updates here.
    std::bitset<513> updated_channels;

    if (xSemaphoreTake(this->rx_cache_mutex_, 0) == pdTRUE) {
      updated_channels = this->rx_pending_channels_;

      for (size_t channel = 1; channel < DMX_PACKET_SIZE; channel++) {
        if (updated_channels.test(channel)) {
          this->rx_data_[channel] = this->rx_cache_data_[channel];
          this->received_channels_.set(channel);
        }
      }

      this->rx_pending_channels_.reset();
      xSemaphoreGive(this->rx_cache_mutex_);
    }

    // Reset the timeout for every valid DMX frame, including frames without slots.
    const bool frame_received = this->rx_frame_pending_.exchange(false, std::memory_order_acq_rel);
    const uint32_t latest_rx_ms = this->rx_last_frame_ms_.load(std::memory_order_acquire);
    new_frame = frame_received || latest_rx_ms != this->last_rx_ms_;
    if (new_frame) {
      this->last_rx_ms_ = latest_rx_ms;
      this->rx_timeout_triggered_ = false;
    }

    if (frame_received || updated_channels.any()) {
#ifdef USE_SENSOR
      this->publish_inputs_(updated_channels);
#endif
    }

#ifdef ESPHOME_DMX_HAS_RDM
    if (this->rdm_enabled_) {
      // Protect RDM synchronization from concurrent access by the RX task.
      if (xSemaphoreTake(this->rdm_mutex_, 0) == pdTRUE) {
        this->register_rdm_channels_();

        // Apply RDM address changes received from the controller.
        if (this->rdm_update_pending_.exchange(false, std::memory_order_acq_rel)) {
          this->sync_rdm_to_numbers_();
        }

        // Apply changes made through ESPHome Number entities.
        this->sync_numbers_to_rdm_();

        xSemaphoreGive(this->rdm_mutex_);
      }
    }
#endif
#endif

    // Unsigned subtraction keeps elapsed-time checks valid across millis() wraparound.
    if (this->timeout_ms_ > 0 && !this->rx_timeout_triggered_ && !new_frame &&
        now - this->last_rx_ms_ >= this->timeout_ms_) {
#ifdef ESPHOME_DMX_HAS_RX_TASK
      const uint32_t newest_rx_ms = this->rx_last_frame_ms_.load(std::memory_order_acquire);
      if (newest_rx_ms != this->last_rx_ms_ || this->rx_frame_pending_.load(std::memory_order_acquire)) {
        this->last_rx_ms_ = newest_rx_ms;
        this->rx_timeout_triggered_ = false;
      } else {
        this->rx_timeout_triggered_ = true;
        this->publish_timeout_();
      }
#else
      this->rx_timeout_triggered_ = true;
      this->publish_timeout_();
#endif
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
void DMXComponent::publish_inputs_(const std::bitset<513> &updated_channels) {
  // Fixed RX channels.
  for (auto &cs : this->static_sensors_) {
    if (cs.channel < 1 || cs.channel > 512) {
      continue;
    }

    // Only publish when this channel was updated.
    if (!updated_channels.test(cs.channel)) {
      continue;
    }

    const float value = static_cast<float>(this->rx_data_[cs.channel]);
    cs.sensor->publish_state(value);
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

      // Use the last received value, even if it was not updated
      // in the current loop iteration.
      const float value = static_cast<float>(this->rx_data_[channel]);
      ds.sensor->publish_state(value);
      continue;
    }

    // Same channel: publish only when it was updated.
    if (!updated_channels.test(channel)) {
      continue;
    }

    const float value = static_cast<float>(this->rx_data_[channel]);
    ds.sensor->publish_state(value);
  }
#endif  // USE_NUMBER
}
#endif  // USE_SENSOR

void DMXComponent::publish_timeout_() {
  // On timeout, sensors publish -1 to indicate loss of DMX signal.
  // Valid DMX channel values are 0..255.
#ifdef USE_SENSOR
  this->received_channels_.reset();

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
