#include "espnow_transport.h"

#if defined(USE_ESP32) || defined(USE_ESP8266)

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <span>

namespace esphome::espnow {

ESPHOME_LOG_TAG(TAG, "espnow.transport");

bool ESPNowTransport::should_send() { return this->parent_ != nullptr && !this->parent_->is_failed(); }

void ESPNowTransport::setup() {
  PacketTransport::setup();
  if (this->is_failed())
    return;

  if (this->parent_ == nullptr) {
    ESP_LOGE(TAG, "ESPNow component not set");
    this->mark_failed();
    return;
  }

  char peer_buf[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  ESP_LOGI(TAG, "Registering ESP-NOW handlers, peer: %s", format_mac_addr_upper(this->peer_address_.data(), peer_buf));

  // Register received handler
  this->parent_->register_receive_handler(this);

  // Register broadcast handler
  this->parent_->register_broadcast_handler(this);
}

void ESPNowTransport::send_packet(const std::vector<uint8_t> &buf) const {
  if (this->parent_ == nullptr) {
    ESP_LOGE(TAG, "ESPNow component not set");
    return;
  }

  if (buf.empty()) {
    ESP_LOGW(TAG, "Attempted to send empty packet");
    return;
  }

  if (buf.size() > ESPNOW_MAX_DATA_LEN) {
    ESP_LOGE(TAG, "Packet too large: %zu bytes (max %u)", buf.size(), (unsigned) ESPNOW_MAX_DATA_LEN);
    return;
  }

  // Send to configured peer address
  this->parent_->send(this->peer_address_.data(), buf.data(), buf.size(), [](esp_err_t err) {
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "Send failed: %d", err);
    }
  });
}

bool ESPNowTransport::on_receive(const ESPNowRecvInfo &info, const uint8_t *data, uint16_t size) {
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  char src_buf[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  ESP_LOGV(TAG, "Received packet of size %u from %s", (unsigned) size, format_mac_addr_upper(info.src_addr, src_buf));
#endif

  if (data == nullptr || size == 0) {
    ESP_LOGW(TAG, "Received empty or null packet");
    return false;
  }

  this->process_(std::span<const uint8_t>(data, size));
  return false;  // Allow other handlers to run
}

bool ESPNowTransport::on_broadcast(const ESPNowRecvInfo &info, const uint8_t *data, uint16_t size) {
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  char src_buf[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  ESP_LOGV(TAG, "Received broadcast packet of size %u from %s", (unsigned) size,
           format_mac_addr_upper(info.src_addr, src_buf));
#endif

  if (data == nullptr || size == 0) {
    ESP_LOGW(TAG, "Received empty or null broadcast packet");
    return false;
  }

  this->process_(std::span<const uint8_t>(data, size));
  return false;  // Allow other handlers to run
}

}  // namespace esphome::espnow

#endif  // USE_ESP32 || USE_ESP8266
