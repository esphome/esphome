
#include "dmx.h"
#include "esphome/core/log.h"
#include "esphome/core/application.h"
#include <utility>
#include <cstdio>

#ifdef USE_ESP32
#include "driver/uart.h"
#endif

namespace esphome::dmx {

ESPHOME_LOG_TAG(TAG, "dmx");

void DMXComponent::setup() {
  this->dmx_port_ = static_cast<dmx_port_t>(this->uart_num_);

  this->rx_data_[0] = 0;
  this->tx_data_[0] = 0;

#ifdef USE_ESP32
  if (uart_is_driver_installed(static_cast<uart_port_t>(this->uart_num_))) {
    ESP_LOGE(TAG, "UART%d is already in use. Check logger and UART configuration.", this->uart_num_);
    this->mark_failed();
    return;
  }
#endif

  dmx_config_t config = DMX_CONFIG_DEFAULT;

  if (this->uart_num_ < 0 || this->uart_num_ >= UART_NUM_MAX) {
    ESP_LOGE(TAG, "Invalid UART number %d; available UARTs are 0-%d", this->uart_num_, UART_NUM_MAX - 1);
    this->mark_failed();
    return;
  }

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

  // Automatically enable DMX transmission in TX mode.
  if (this->mode_ == DMXMode::DMX_MODE_TX) {
    this->enable_tx();
    ESP_LOGI(TAG, "DMX transmitter enabled");
  }

}

void DMXComponent::loop() {
  const uint32_t now = App.get_loop_component_start_time();

  // RX mode: receive DMX
  if (this->mode_ == DMXMode::DMX_MODE_RX) {
    dmx_packet_t packet{};

    const size_t received_size = dmx_receive_num(this->dmx_port_, &packet, DMX_PACKET_SIZE, 1);

    if (received_size > 0) {
      // Handle valid RDM packets immediately.
      if (packet.is_rdm) {
        return;
      }

      // Handle normal DMX packets, including shorter-than-expected frames.
      if ((packet.err == DMX_OK || packet.err == DMX_ERR_NOT_ENOUGH_SLOTS) && !packet.is_rdm && packet.sc == 0x00) {
        const size_t packet_size = packet.size;

        if (packet_size == 0 || packet_size > DMX_PACKET_SIZE) {
          ESP_LOGW(TAG, "Ignoring invalid DMX packet size (%u bytes)", static_cast<unsigned>(packet_size));
        } else {
          const size_t bytes_read = dmx_read(this->dmx_port_, this->rx_data_, packet_size);

          if (bytes_read == packet_size) {
            this->last_rx_ms_ = now;
            this->rx_timeout_triggered_ = false;
            this->publish_inputs_(packet_size);
          } else {
            ESP_LOGW(TAG, "Incomplete DMX read: expected %u bytes, received %u", static_cast<unsigned>(packet_size),
                     static_cast<unsigned>(bytes_read));
          }
        }
      } else if (packet.err != DMX_OK && packet.err != DMX_ERR_NOT_ENOUGH_SLOTS) {
        ESP_LOGW(TAG, "DMX error: %d", packet.err);
      }
    }
    if (!this->rx_timeout_triggered_ &&
        now - this->last_rx_ms_ >= this->timeout_ms_) {
      this->publish_timeout_();
      this->rx_timeout_triggered_ = true;
    }
    return;
  }

  // TX mode: ESPHome is the DMX controller.
  if (this->mode_ == DMXMode::DMX_MODE_TX && this->tx_enabled_) {
    if (now - this->last_tx_ms_ >= this->tx_interval_ms_) {
      this->send_universe_();
    }
  }
}

void DMXComponent::publish_inputs_(size_t received_size) {
  // Fixed RX channels.
  for (auto &cs : this->static_sensors_) {
    if (cs.channel < 1 || cs.channel > 512) {
      continue;
    }

    if (cs.channel >= received_size) {
      continue;
    }

    const float value = static_cast<float>(this->rx_data_[cs.channel]);

    cs.sensor->publish_state(value);
  }

  // Dynamic RX channels.
  for (auto &ds : this->dynamic_sensors_) {
    if (ds.channel_number == nullptr || !ds.channel_number->has_state()) {
      continue;
    }

    const float channel_value = ds.channel_number->state;

    if (!std::isfinite(channel_value) || channel_value < 1.0f || channel_value > 512.0f) {
      continue;
    }

    const uint16_t channel = static_cast<uint16_t>(channel_value);

    if (static_cast<float>(channel) != channel_value) {
      continue;
    }

    if (channel >= received_size) {
      continue;
    }

    const float value = static_cast<float>(this->rx_data_[channel]);

    ds.sensor->publish_state(value);
  }
}

void DMXComponent::publish_timeout_() {
  for (auto &cs : this->static_sensors_) {
    cs.sensor->publish_state(-1);
  }

  for (auto &ds : this->dynamic_sensors_) {
    ds.sensor->publish_state(-1);
  }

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

  this->tx_dirty_ = false;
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

void DMXComponent::set_slots(uint16_t first_channel, const uint8_t *values, size_t count) {
  if (values == nullptr || count == 0 || first_channel < 1 || first_channel > 512) {
    return;
  }

  // Avoid writing beyond channel 512.
  // Invalid ranges are ignored as a whole.
  if (count > (513U - static_cast<size_t>(first_channel))) {
    return;
  }

  bool changed = false;

  for (size_t i = 0; i < count; i++) {
    const size_t index = static_cast<size_t>(first_channel) + i;

    if (this->tx_data_[index] != values[i]) {
      this->tx_data_[index] = values[i];
      changed = true;
    }
  }

  if (changed) {
    this->tx_dirty_ = true;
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

  ESP_LOGCONFIG(TAG, "  TX interval: %u ms", static_cast<unsigned>(this->tx_interval_ms_));
}

light::LightTraits DMXLightOutput::get_traits() {
  auto traits = light::LightTraits();

  switch (this->light_type_) {
    case DMXLightType::DMX_LIGHT_TYPE_DIMMER:
      traits.set_supported_color_modes({light::ColorMode::BRIGHTNESS});
      break;

    case DMXLightType::DMX_LIGHT_TYPE_RGB:
      traits.set_supported_color_modes({light::ColorMode::RGB});
      break;

    case DMXLightType::DMX_LIGHT_TYPE_RGBW:
      traits.set_supported_color_modes({light::ColorMode::RGB_WHITE});
      break;
  }

  return traits;
}

void DMXLightOutput::write_state(light::LightState *state) {
  if (this->parent_ == nullptr || state == nullptr) {
    return;
  }

  uint8_t values[4]{};
  size_t count = 0;

  switch (this->light_type_) {
    case DMXLightType::DMX_LIGHT_TYPE_DIMMER: {
      float brightness;
      state->current_values_as_brightness(&brightness);

      values[0] = static_cast<uint8_t>(std::lroundf(brightness * 255.0f));

      count = 1;
      break;
    }

    case DMXLightType::DMX_LIGHT_TYPE_RGB: {
      float red, green, blue;
      state->current_values_as_rgb(&red, &green, &blue);

      values[0] = static_cast<uint8_t>(std::lroundf(red * 255.0f));
      values[1] = static_cast<uint8_t>(std::lroundf(green * 255.0f));
      values[2] = static_cast<uint8_t>(std::lroundf(blue * 255.0f));

      count = 3;
      break;
    }

    case DMXLightType::DMX_LIGHT_TYPE_RGBW: {
      float red, green, blue, white;
      state->current_values_as_rgbw(&red, &green, &blue, &white);

      values[0] = static_cast<uint8_t>(std::lroundf(red * 255.0f));
      values[1] = static_cast<uint8_t>(std::lroundf(green * 255.0f));
      values[2] = static_cast<uint8_t>(std::lroundf(blue * 255.0f));
      values[3] = static_cast<uint8_t>(std::lroundf(white * 255.0f));

      count = 4;
      break;
    }
  }

  this->parent_->set_slots(this->first_channel_, values, count);
}

}  // namespace esphome::dmx
