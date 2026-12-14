#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"

#if defined(USE_ESP32) || defined(USE_ESP8266)

#include "esphome/core/event_pool.h"
#include "esphome/core/lock_free_queue.h"
#include "espnow_packet.h"
#include "espnow_types.h"

#if defined(USE_WIFI) && defined(USE_WIFI_CONNECT_STATE_LISTENERS)
#include "esphome/components/wifi/wifi_component.h"
#endif

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace esphome::espnow {

using peer_address_t = std::array<uint8_t, ESP_NOW_ETH_ALEN>;

/// A short description of an ESP-NOW error code, for logging.
const LogString *espnow_error_to_str(esp_err_t error);

enum class ESPNowTriggers : uint8_t {
  TRIGGER_NONE = 0,
  ON_NEW_PEER = 1,
  ON_RECEIVE = 2,
  ON_BROADCAST = 3,
  ON_SUCCEED = 10,
  ON_FAILED = 11,
};

enum ESPNowState : uint8_t {
  /** Nothing has been initialized yet. */
  ESPNOW_STATE_OFF = 0,
  /** ESPNOW is disabled. */
  ESPNOW_STATE_DISABLED,
  /** ESPNOW is enabled. */
  ESPNOW_STATE_ENABLED,
};

struct ESPNowPeer {
  uint8_t address[ESP_NOW_ETH_ALEN];  // MAC address of the peer

  bool operator==(const ESPNowPeer &other) const { return memcmp(this->address, other.address, ESP_NOW_ETH_ALEN) == 0; }
  bool operator==(const uint8_t *other) const { return memcmp(this->address, other, ESP_NOW_ETH_ALEN) == 0; }
};

/// Handler interface for receiving ESPNow packets from unknown peers
/// Components should inherit from this class to handle incoming ESPNow data
class ESPNowUnknownPeerHandler {
 public:
  /// Called when an ESPNow packet is received from an unknown peer
  /// @param info Information about the received packet (sender MAC, etc.)
  /// @param data Pointer to the received data payload
  /// @param size Size of the received data in bytes
  /// @return true if the packet was handled, false otherwise
  virtual bool on_unknown_peer(const ESPNowRecvInfo &info, const uint8_t *data, uint16_t size) = 0;
};

/// Handler interface for receiving ESPNow packets
/// Components should inherit from this class to handle incoming ESPNow data
class ESPNowReceivedPacketHandler {
 public:
  /// Called when an ESPNow packet is received
  /// @param info Information about the received packet (sender MAC, etc.)
  /// @param data Pointer to the received data payload
  /// @param size Size of the received data in bytes
  /// @return true if the packet was handled, false otherwise
  virtual bool on_receive(const ESPNowRecvInfo &info, const uint8_t *data, uint16_t size) = 0;
};
/// Handler interface for receiving ESPNow broadcast packets
/// Components should inherit from this class to handle incoming ESPNow data
class ESPNowBroadcastHandler {
 public:
  /// Called when an ESPNow broadcast packet is received
  /// @param info Information about the received packet (sender MAC, etc.)
  /// @param data Pointer to the received data payload
  /// @param size Size of the received data in bytes
  /// @return true if the packet was handled, false otherwise
  virtual bool on_broadcast(const ESPNowRecvInfo &info, const uint8_t *data, uint16_t size) = 0;
};

#if defined(USE_WIFI) && defined(USE_WIFI_CONNECT_STATE_LISTENERS)
class ESPNowComponent final : public Component, public wifi::WiFiConnectStateListener {
#else
class ESPNowComponent final : public Component {
#endif
 public:
  ESPNowComponent();
  void setup() override;
  void loop() override;
  void dump_config() override;

  float get_setup_priority() const override { return setup_priority::LATE; }

  // Add a peer to the internal list of peers
  void add_peer(peer_address_t address) {
    ESPNowPeer peer;
    memcpy(peer.address, address.data(), ESP_NOW_ETH_ALEN);
    this->peers_.push_back(peer);
  }
  // Add a peer with the esp_now api and add to the internal list if doesn't exist already
  esp_err_t add_peer(const uint8_t *peer);
  // Remove a peer with the esp_now api and remove from the internal list if exists
  esp_err_t del_peer(const uint8_t *peer);
  // Action entry points; distinct names because add_peer(peer_address_t) only fills the boot-time list
  esp_err_t add_peer_from_action(const peer_address_t &address) { return this->add_peer(address.data()); }
  esp_err_t del_peer_from_action(const peer_address_t &address) { return this->del_peer(address.data()); }

  void set_wifi_channel(uint8_t channel) { this->wifi_channel_ = channel; }
  void apply_wifi_channel();
  void set_channel_from_action(uint8_t channel) {
    if (this->is_wifi_enabled())
      return;
    this->set_wifi_channel(channel);
    this->apply_wifi_channel();
  }
  uint8_t get_wifi_channel();

  void set_auto_add_peer(bool value) { this->auto_add_peer_ = value; }
  bool get_auto_add_peer() const { return this->auto_add_peer_; }
#ifdef USE_ESPNOW_DATA_RATE
  void set_data_rate(ESPNowDataRate rate) { this->data_rate_ = rate; }
#endif

#if defined(USE_WIFI) && defined(USE_WIFI_CONNECT_STATE_LISTENERS)
  // WiFiConnectStateListener interface: refresh the cached channel after each (re)connect
  void on_wifi_connect_state(StringRef ssid, std::span<const uint8_t, 6> bssid) override;
#endif

  void enable();
  void disable();
  bool is_disabled() const { return this->state_ == ESPNOW_STATE_DISABLED; };
  void set_enable_on_boot(bool enable_on_boot) { this->enable_on_boot_ = enable_on_boot; }
  bool is_wifi_enabled();

  /// @brief Queue a packet to be sent to a specific peer address.
  /// This method will add the packet to the internal queue and
  /// call the callback when the packet is sent.
  /// Only one packet will be sent at any given time and the next one will not be sent until
  /// the previous one has been acknowledged or failed.
  /// @param peer_address MAC address of the peer to send the packet to
  /// @param payload Data payload to send
  /// @param callback Callback to call when the send operation is complete
  /// @return ESP_OK on success, or an error code on failure
  esp_err_t send(const uint8_t *peer_address, const uint8_t *payload, size_t size) {
    ESPNowSendPacket *packet;
    esp_err_t err = this->prepare_send_(peer_address, payload, size, packet);
    if (err == ESP_OK)
      this->queue_send_(packet);
    return err;
  }
  /// The callback may be any callable taking an esp_err_t; nullptr, a null pointer or an empty std::function sets none.
  /// It is stored only when the packet is queued, so on an error return the caller still owns it.
  template<typename F> esp_err_t send(const uint8_t *peer_address, const uint8_t *payload, size_t size, F &&callback) {
    using DecayF = std::decay_t<F>;
    if constexpr (std::is_null_pointer_v<DecayF>) {
      return this->send(peer_address, payload, size);
    } else {
      if constexpr (std::is_pointer_v<DecayF> || IsStdFunction<DecayF>::value) {
        if (!callback)
          return this->send(peer_address, payload, size);
      }
      ESPNowSendPacket *packet;
      esp_err_t err = this->prepare_send_(peer_address, payload, size, packet);
      if (err != ESP_OK)
        return err;
      packet->set_callback(std::forward<F>(callback));
      this->queue_send_(packet);
      return ESP_OK;
    }
  }
  esp_err_t send(const uint8_t *peer_address, const std::vector<uint8_t> &payload) {
    return this->send(peer_address, payload.data(), payload.size());
  }
  template<typename F> esp_err_t send(const uint8_t *peer_address, const std::vector<uint8_t> &payload, F &&callback) {
    return this->send(peer_address, payload.data(), payload.size(), std::forward<F>(callback));
  }
  /// How many more packets send() can queue now; they share one pool.
  size_t get_send_queue_free() const {
    return MAX_ESP_NOW_SEND_QUEUE_SIZE - 1 - this->send_packet_queue_.size() - (this->current_send_packet_ != nullptr);
  }

  void register_receive_handler(ESPNowReceivedPacketHandler *handler) { this->receive_handlers_.push_back(handler); }
  void register_unknown_peer_handler(ESPNowUnknownPeerHandler *handler) {
    this->unknown_peer_handlers_.push_back(handler);
  }
  void register_broadcast_handler(ESPNowBroadcastHandler *handler) { this->broadcast_handlers_.push_back(handler); }

  // Entry points for the radio driver callbacks in espnow_platform_*.cpp; they run outside the main loop and
  // only queue the event
  void packet_received(const uint8_t *src_addr, const uint8_t *des_addr, const uint8_t *data, int size, int8_t rssi,
                       uint32_t timestamp);
  void send_reported(const uint8_t *mac_addr, esp_now_send_status_t status);

 protected:
  template<typename T> struct IsStdFunction : std::false_type {};
  template<typename S> struct IsStdFunction<std::function<S>> : std::true_type {};

  void enable_();
  void send_();
  /// Check the send and load a pool packet with the data; packet is set only on ESP_OK
  esp_err_t prepare_send_(const uint8_t *peer_address, const uint8_t *payload, size_t size, ESPNowSendPacket *&packet);
  void queue_send_(ESPNowSendPacket *packet);

  std::vector<ESPNowUnknownPeerHandler *> unknown_peer_handlers_;
  std::vector<ESPNowReceivedPacketHandler *> receive_handlers_;
  std::vector<ESPNowBroadcastHandler *> broadcast_handlers_;

  std::vector<ESPNowPeer> peers_{};

  uint8_t own_address_[ESP_NOW_ETH_ALEN]{0};
  LockFreeQueue<ESPNowPacket, MAX_ESP_NOW_RECEIVE_QUEUE_SIZE> receive_packet_queue_{};
  // Pool sized to queue capacity (SIZE-1) because LockFreeQueue<T,N> is a ring
  // buffer that holds N-1 elements. This guarantees allocate() returns nullptr
  // before push() can fail, preventing a pool slot leak.
  EventPool<ESPNowPacket, MAX_ESP_NOW_RECEIVE_QUEUE_SIZE - 1> receive_packet_pool_{};

  LockFreeQueue<ESPNowSendPacket, MAX_ESP_NOW_SEND_QUEUE_SIZE> send_packet_queue_{};
  // Pool sized to queue capacity (SIZE-1) — see receive_packet_pool_ comment.
  EventPool<ESPNowSendPacket, MAX_ESP_NOW_SEND_QUEUE_SIZE - 1> send_packet_pool_{};
  ESPNowSendPacket *current_send_packet_{nullptr};  // Currently sending packet, nullptr if none

  uint8_t wifi_channel_{0};
  ESPNowState state_{ESPNOW_STATE_OFF};

  bool auto_add_peer_{false};
  bool enable_on_boot_{true};
#ifdef USE_ESPNOW_DATA_RATE
  ESPNowDataRate data_rate_{ESPNowDataRate::ESPNOW_DATA_RATE_1M};
#endif
};

extern ESPNowComponent *global_esp_now;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

}  // namespace esphome::espnow

#endif  // USE_ESP32 || USE_ESP8266
