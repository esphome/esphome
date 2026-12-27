// Platform-neutral ble_client engine on the ble_device_base GATT contract.
//
// Compiled on every platform with a GATT backend except esp32, which keeps
// the legacy BLEClientBase engine (ble_client.h) until its raw-gattc node
// family migrates - the exclusive gates make the same class names resolve to
// exactly one definition per build, so codegen is shared.
//
// Connects are sighting-gated like the legacy engine: the client is a parsed
// advertisement listener, captures the peer's address type from the sighting,
// and asks the backend to connect only when enabled and idle.

#pragma once

#include "esphome/core/defines.h"

#if defined(USE_BLE_CLIENT_GATT_NODES) && !defined(USE_BLE_CLIENT_LEGACY_ENGINE)

#include "ble_client_node.h"
#include "connect_backoff.h"
#include "esphome/components/ble_device_base/ble_device.h"
#include "esphome/components/ble_device_base/ble_gatt_client.h"
#include "esphome/components/bluetooth_connection/bluetooth_connection.h"
#include "esphome/components/bluetooth_connection/bluetooth_connection_gatt_backend.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include <cstdint>
#include <utility>

namespace esphome::ble_client {

class BLEClient : public Component,
                  public ble_device_base::ESPBTDeviceListener,
                  public ble_device_base::GattClientListener {
 public:
  void dump_config() override;

  // Public field for legacy parity (the switch platform republishes it).
  bool enabled{true};

  void set_backend(ble_device_base::BLEGattConnection *backend) {
    this->backend_ = backend;
    backend->set_listener(this);
  }
  void set_address(uint64_t address);
  uint64_t get_address() const { return this->address_; }
  void set_auto_connect(bool auto_connect) { this->auto_connect_ = auto_connect; }
  void set_enabled(bool enabled);
  const char *address_str() const { return this->address_str_; }

  void register_ble_node(BLEClientNode *node);
  // One registration spelling shared with the esp32 engine's bridge.
  void register_gatt_node(BLEClientNode *node) { this->register_ble_node(node); }

  // An accepted teardown already owns the link: the pending report cannot be
  // a connect. state_ stays put so that report still fires on_disconnect.
  bool connected() const { return this->state_ == State::STATE_CONNECTED && !this->cancel_requested_; }
  bool idle() const { return this->state_ == State::STATE_IDLE; }

  /// Valid only during on_connected().
  GattCharacteristicRef find_gatt_characteristic(const ble_device_base::ESPBTUUID &service,
                                                 const ble_device_base::ESPBTUUID &chr);
  /// Handle of a characteristic's CCCD, 0 = none. Valid only during on_connected().
  uint16_t find_gatt_cccd(uint16_t handle);

  /// Action-initiated connect (no sighting needed; uses the last captured
  /// address type, public until a sighting arrives). No-op unless idle.
  void connect();
  void disconnect();

  /// Legacy-named deferral used by the automation twins: neutral listener
  /// callbacks run inside the backend's event drain, so automation chain
  /// continuations must leave that stack first.
  template<typename F> void run_later(F &&f) { this->defer(std::forward<F>(f)); }  // NOLINT

  // Backend ops for nodes and actions - the frozen node-facing surface.
  // Subscribing means notify_characteristic plus a CCCD write_descriptor
  // (the caller's job per the contract).
  // The backend runs one operation at a time: a write waits its turn, a read
  // is refused while another operation runs.
  int write_characteristic(uint16_t handle, const uint8_t *data, uint16_t len, bool response,
                           const BLEClientNode *writer = nullptr) {
    return this->submit_write_(response ? WriteType::WRITE_TYPE_REQUEST : WriteType::WRITE_TYPE_COMMAND, handle, data,
                               len, writer);
  }
  int read_characteristic(uint16_t handle) { return this->backend_->read_characteristic(handle); }
  int read_descriptor(uint16_t handle) { return this->backend_->read_descriptor(handle); }
  int write_descriptor(uint16_t handle, const uint8_t *data, uint16_t len) {
    return this->submit_write_(WriteType::WRITE_TYPE_DESCRIPTOR, handle, data, len, nullptr);
  }
  /// During on_write_result(): whether the result belongs to a write this node passed itself as writer for.
  bool is_result_for(const BLEClientNode *node) const { return this->op_writer_ == node; }
  int notify_characteristic(uint16_t handle, bool enable) {
    return this->backend_->notify_characteristic(handle, enable);
  }
  int pair() { return this->backend_->pair(); }
  int unpair() { return bluetooth_connection::unpair_device(this->address_); }

  // Automation callback registration.
  template<typename F> void add_on_connect_callback(F &&callback) {
    this->connect_callbacks_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_disconnect_callback(F &&callback) {
    this->disconnect_callbacks_.add(std::forward<F>(callback));
  }
  // Fired when a connect attempt dies before being established; the user
  // on_disconnect trigger deliberately does NOT fire here (legacy parity).
  template<typename F> void add_on_connect_failed_callback(F &&callback) {
    this->connect_failed_callbacks_.add(std::forward<F>(callback));
  }
  // Fired at once when a link or connect attempt ends, before the deferred callbacks above; must not run user code.
  template<typename F> void add_on_idle_callback(F &&callback) { this->idle_callbacks_.add(std::forward<F>(callback)); }

  // ---- ble_device_base::ESPBTDeviceListener ----
  bool parse_device(const ble_device_base::ESPBTDevice &device) override;

  // ---- ble_device_base::GattClientListener ----
  void on_connection_state(bool connected, uint16_t mtu, int error) override;
  void on_service_discovery_done(int error) override;
  void on_read_result(uint16_t handle, const uint8_t *data, uint16_t len, int error) override;
  void on_write_result(uint16_t handle, int error) override;
  void on_notify_data(uint16_t handle, const uint8_t *data, uint16_t len) override;
  void on_notify_state(uint16_t handle, bool enabled, int error) override;
  void on_pairing_result(int status) override;

 protected:
  enum class State : uint8_t { STATE_IDLE, STATE_CONNECTING, STATE_DISCOVERING, STATE_CONNECTED };

  enum class WriteType : uint8_t { WRITE_TYPE_REQUEST, WRITE_TYPE_COMMAND, WRITE_TYPE_DESCRIPTOR };
  // One heap block per waiting write; the payload follows the header.
  struct PendingWrite {
    PendingWrite *next;
    const BLEClientNode *writer;
    uint16_t handle;
    uint16_t len;
    WriteType type;
    uint8_t *data() { return reinterpret_cast<uint8_t *>(this + 1); }
  };

  void attempt_connect_();
  int submit_write_(WriteType type, uint16_t handle, const uint8_t *data, uint16_t len, const BLEClientNode *writer);
  int start_write_(WriteType type, uint16_t handle, const uint8_t *data, uint16_t len, const BLEClientNode *writer);
  /// Unlink and return the oldest waiting write, or nullptr.
  RAMUniquePtr<PendingWrite> pop_write_();
  void start_next_write_();

  // Group 1: pointers / containers
  ble_device_base::BLEGattConnection *backend_{nullptr};
  // Codegen-sized (ESPHOME_BLE_CLIENT_MAX_NODES); filled during setup.
  StaticVector<BLEClientNode *, ESPHOME_BLE_CLIENT_MAX_NODES> nodes_;

  PendingWrite *pending_writes_{nullptr};
  const BLEClientNode *op_writer_{nullptr};  // sender of the write in flight or being reported

  // Group 2: 8-byte types
  uint64_t address_{0};

  // Group 3: callback managers (pointer-sized when empty)
  LazyCallbackManager<void()> connect_callbacks_;
  LazyCallbackManager<void()> disconnect_callbacks_;
  LazyCallbackManager<void()> connect_failed_callbacks_;
  LazyCallbackManager<void()> idle_callbacks_;

  // Group 4: 4-byte types
  // Backoff so an undiscoverable database or a dead peer cannot produce a
  // battery-draining connect loop.
  ConnectBackoff backoff_;

  // Group 5: arrays
  char address_str_[MAC_ADDRESS_PRETTY_BUFFER_SIZE]{};

  // Group 6: 1-byte types
  State state_{State::STATE_IDLE};
  uint8_t address_type_{0};  // BLE_ADDR_TYPE_*, captured from the sighting
  // Distinguishes a captured public type from the never-sighted default.
  bool address_type_known_{false};
  bool auto_connect_{true};
  // A user-initiated teardown in flight; its failure report is not a
  // connect failure and must not feed the backoff.
  bool cancel_requested_{false};
  // Results are being delivered or waiting writes started; a write made now joins the queue.
  bool settling_{false};
};

}  // namespace esphome::ble_client

#endif  // USE_BLE_CLIENT_GATT_NODES && !USE_BLE_CLIENT_LEGACY_ENGINE
