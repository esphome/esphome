#pragma once

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif

#include <map>
#include <span>
#include <vector>

/**
 * Providing packet encoding functions for exchanging data with a remote host.
 *
 * A transport is required to send the data; this is provided by a child class.
 * The child class should implement the virtual functions send_packet_ and get_max_packet_size_.
 * On receipt of a data packet, it should call `this->process_()` with the data.
 */

namespace esphome::packet_transport {

// std::less provides allocation-free comparison with const char *
template<typename T> using string_map_t = std::map<std::string, T, std::less<>>;

struct Provider {
  const char *name;
  // 8 key words, possibly PROGMEM, or nullptr when the provider is not encrypted
  const uint32_t *encryption_key;
  uint32_t last_code[2];
  uint32_t last_key_response_time;
#ifdef USE_STATUS_SENSOR
  binary_sensor::BinarySensor *status_sensor;
#endif
};

template<typename T> struct RemoteEntity {
  T *sensor;
  const char *id;
  const Provider *provider;
};

class PacketTransport;

#ifdef USE_SENSOR
struct Sensor {
  sensor::Sensor *sensor;
  const char *id;
  bool updated;
  PacketTransport *parent;
};
#endif
#ifdef USE_BINARY_SENSOR
struct BinarySensor {
  binary_sensor::BinarySensor *sensor;
  const char *id;
  bool updated;
  PacketTransport *parent;
};
#endif

class PacketTransport : public PollingComponent {
 public:
  void setup() override;
  void loop() override;
  void update() override;
  void dump_config() override;

  void set_provider_storage(std::span<Provider> storage) { this->providers_.init(storage); }
#ifdef USE_SENSOR
  void set_sensor_storage(std::span<Sensor> storage) { this->sensors_.init(storage); }
  void add_sensor(const char *id, sensor::Sensor *sensor) {
    Sensor st{sensor, id, true, this};
    this->sensors_.push_back(st);
  }
  void set_remote_sensor_storage(std::span<RemoteEntity<sensor::Sensor>> storage) {
    this->remote_sensors_.init(storage);
  }
  void add_remote_sensor(const char *hostname, const char *remote_id, sensor::Sensor *sensor) {
    this->remote_sensors_.push_back({sensor, remote_id, this->add_provider(hostname)});
  }
#endif
#ifdef USE_BINARY_SENSOR
  void set_binary_sensor_storage(std::span<BinarySensor> storage) { this->binary_sensors_.init(storage); }
  void add_binary_sensor(const char *id, binary_sensor::BinarySensor *sensor) {
    BinarySensor st{sensor, id, true, this};
    this->binary_sensors_.push_back(st);
  }
  void set_remote_binary_sensor_storage(std::span<RemoteEntity<binary_sensor::BinarySensor>> storage) {
    this->remote_binary_sensors_.init(storage);
  }
  void add_remote_binary_sensor(const char *hostname, const char *remote_id, binary_sensor::BinarySensor *sensor) {
    this->remote_binary_sensors_.push_back({sensor, remote_id, this->add_provider(hostname)});
  }
#endif

  /// The provider with this name, added if new; nullptr if the storage sized by code generation is full
  Provider *add_provider(const char *hostname);

  void set_is_provider(bool is_provider) { this->is_provider_ = is_provider; }
  /// key is 8 words that outlive the component; PROGMEM is fine, xxtea reads aligned words
  void set_encryption_key(const uint32_t *key) { this->encryption_key_ = key; }
  void set_rolling_code_enable(bool enable) { this->rolling_code_enable_ = enable; }
  void set_ping_pong_enable(bool enable) { this->ping_pong_enable_ = enable; }
  void set_ping_pong_recycle_time(uint32_t recycle_time) { this->ping_pong_recycle_time_ = recycle_time; }
  void set_provider_encryption(const char *name, const uint32_t *key) {
    if (auto *provider = this->add_provider(name))
      provider->encryption_key = key;
  }
#ifdef USE_STATUS_SENSOR
  void set_provider_status_sensor(const char *name, binary_sensor::BinarySensor *sensor) {
    if (auto *provider = this->add_provider(name))
      provider->status_sensor = sensor;
  }
#endif
  void set_platform_name(const char *name) { this->platform_name_ = name; }

 protected:
  // child classes must implement this
  virtual void send_packet(const std::vector<uint8_t> &buf) const = 0;
  virtual size_t get_max_packet_size() = 0;
  // Largest packet that can arrive while the transport runs; sizes the decrypt buffer. Override where
  // get_max_packet_size() changes at runtime.
  virtual size_t get_max_receive_size() { return this->get_max_packet_size(); }
  virtual bool should_send() { return true; }

  // to be called by child classes when a data packet is received.
  void process_(std::span<const uint8_t> data);
  bool init_decrypt_buffer_();
  void send_data_(bool all);
  void flush_();
  void add_data_(uint8_t key, const char *id, float data);
  void add_data_(uint8_t key, const char *id, uint32_t data);
  void increment_code_();
  void add_binary_data_(uint8_t key, const char *id, bool data);
  void init_data_();

  bool updated_{};
  uint32_t ping_key_{};
  uint32_t rolling_code_[2]{};
  bool rolling_code_enable_{};
  bool ping_pong_enable_{};
  uint32_t ping_pong_recycle_time_{};
  uint32_t last_key_time_{};
  bool resend_ping_key_{};
  bool is_provider_{};
  // Words in decrypt_buffer_, allocated in setup() when a provider is encrypted
  uint16_t decrypt_words_{};
  const char *name_{};
  ESPPreferenceObject pref_{};

  const uint32_t *encryption_key_{nullptr};
  // Received packets are decrypted here, never in the caller's buffer, which other listeners also read
  RAMUniquePtr<uint32_t[]> decrypt_buffer_;

#ifdef USE_SENSOR
  StaticFixedVector<Sensor> sensors_;
  StaticFixedVector<RemoteEntity<sensor::Sensor>> remote_sensors_;
#endif
#ifdef USE_BINARY_SENSOR
  StaticFixedVector<BinarySensor> binary_sensors_;
  StaticFixedVector<RemoteEntity<binary_sensor::BinarySensor>> remote_binary_sensors_;
#endif

  StaticFixedVector<Provider> providers_;
  std::vector<uint8_t> ping_header_{};
  std::vector<uint8_t> header_{};
  std::vector<uint8_t> data_{};
  string_map_t<uint32_t> ping_keys_{};
  const char *platform_name_{""};
  void add_key_(const char *name, uint32_t key);
  void send_ping_pong_request_();

  bool is_encrypted_() const { return this->encryption_key_ != nullptr; }
  Provider *find_provider_(const char *name);
};

}  // namespace esphome::packet_transport
