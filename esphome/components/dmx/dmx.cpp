
#include "dmx.h"
#include "esphome/core/log.h"
#include "esphome/core/application.h"
#include <cmath>

#ifdef USE_ESP32
#include "driver/uart.h"
#include "soc/soc_caps.h"
#endif

namespace esphome::dmx {

ESPHOME_LOG_TAG(TAG, "dmx");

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

    // Only check timeout when explicitly configured.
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
}

}  // namespace esphome::dmx
