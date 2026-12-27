#include "ble_client_gatt.h"

#if defined(USE_BLE_CLIENT_GATT_NODES) && !defined(USE_BLE_CLIENT_LEGACY_ENGINE)

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <cstring>

namespace esphome::ble_client {

ESPHOME_LOG_TAG(TAG, "ble_client");

static constexpr uint8_t MAX_PENDING_WRITES = 8;

void BLEClient::register_ble_node(BLEClientNode *node) {
  node->set_ble_client_parent(this);
  if (this->nodes_.size() == ESPHOME_BLE_CLIENT_MAX_NODES) {
    // push_back past capacity is a silent no-op; an undersized slot count
    // must be loud at boot, not an unresolvable node at runtime.
    ESP_LOGE(TAG, "[%s] Node capacity exceeded; node dropped", this->address_str_);
    this->status_set_error(LOG_STR("node capacity exceeded"));
    return;
  }
  this->nodes_.push_back(node);
}

void BLEClient::set_address(uint64_t address) {
  this->address_ = address;
  uint8_t mac[6];
  ble_device_base::uint64_to_mac_msb_first(address, mac);
  format_mac_addr_upper(mac, this->address_str_);
}

void BLEClient::set_enabled(bool enabled) {
  if (enabled == this->enabled)
    return;
  ESP_LOGI(TAG, "[%s] %s", this->address_str_, enabled ? "Enabled" : "Disabled");
  this->enabled = enabled;
  if (!enabled) {
    this->disconnect();
    return;
  }
  // A re-enable clears the backoff; the next sighting connects (legacy
  // parity: enabling does not itself connect).
  this->backoff_.reset();
}

bool BLEClient::parse_device(const ble_device_base::ESPBTDevice &device) {
  if (device.address_uint64() != this->address_)
    return false;
  // The sighting is the source of truth for the address type.
  this->address_type_ = device.get_address_type();
  this->address_type_known_ = true;
  if (!this->enabled || !this->auto_connect_ || this->state_ != State::STATE_IDLE)
    return true;
  if (this->backoff_.holding_off())
    return true;
  this->attempt_connect_();
  return true;
}

void BLEClient::connect() {
  if (this->state_ != State::STATE_IDLE) {
    ESP_LOGD(TAG, "[%s] Connect requested while busy, ignoring", this->address_str_);
    return;
  }
  // An absent peer can inhibit scanning for the backend's full connect
  // timeout, so this is worth a breadcrumb - but it is a supported action.
  ESP_LOGI(TAG, "[%s] Connecting on request", this->address_str_);
  if (!this->address_type_known_) {
    // Legacy parity: without a sighting the address type defaults to
    // public, which never matches a random-static peer.
    ESP_LOGW(TAG, "[%s] No sighting yet; assuming a public address type", this->address_str_);
  }
  this->attempt_connect_();
}

void BLEClient::attempt_connect_() {
  int err = this->backend_->connect(this->address_, this->address_type_);
  if (err != 0) {
    // A refused connect never produces a callback: stay idle, charge the
    // backoff, and resolve any waiting connect action through the failure
    // path so its chain terminates.
    ESP_LOGW(TAG, "[%s] Connect refused, err=%d", this->address_str_, err);
    this->backoff_.register_failure(this->address_str_);
    this->idle_callbacks_.call();
    this->defer([this]() { this->connect_failed_callbacks_.call(); });
    return;
  }
  ESP_LOGD(TAG, "[%s] Connecting", this->address_str_);
  this->state_ = State::STATE_CONNECTING;
}

void BLEClient::disconnect() {
  if (this->state_ == State::STATE_IDLE) {
    ESP_LOGD(TAG, "[%s] Disconnect requested while idle, ignoring", this->address_str_);
    return;
  }
  if (this->cancel_requested_) {
    // The accepted teardown still reports; a refused second gatt_disconnect()
    // would settle the link twice (phantom connect failure, backoff charge).
    ESP_LOGD(TAG, "[%s] Disconnect already in flight, ignoring", this->address_str_);
    return;
  }
  // A deliberate teardown's failure report must not feed the backoff.
  this->cancel_requested_ = true;
  int err = this->backend_->gatt_disconnect();
  if (err != 0) {
    // Refused synchronously: backend and client disagree about the link
    // state. Warn, then settle through the deliberate-cancel path.
    ESP_LOGW(TAG, "[%s] Disconnect refused, err=%d; settling locally", this->address_str_, err);
    this->on_connection_state(false, 0, err);
  }
}

void BLEClient::on_connection_state(bool connected, uint16_t mtu, int error) {
  if (connected) {
    this->state_ = State::STATE_DISCOVERING;
    int discover_err = this->backend_->discover_services();
    if (discover_err != 0) {
      // Synchronous refusal: no discovery completion will follow.
      ESP_LOGW(TAG, "[%s] Service discovery refused, err=%d", this->address_str_, discover_err);
      this->backoff_.register_failure(this->address_str_);
      // Deliberate teardown: its report must not charge the backoff again.
      this->disconnect();
    }
    return;
  }
  bool was_connected = this->state_ == State::STATE_CONNECTED;
  bool cancelled = this->cancel_requested_;
  this->cancel_requested_ = false;
  this->state_ = State::STATE_IDLE;
  // Waiting writes die with the link; on_disconnected() stops their owners.
  while (this->pop_write_()) {
  }
  this->idle_callbacks_.call();
  if (was_connected) {
    ESP_LOGI(TAG, "[%s] Disconnected, status=%d", this->address_str_, error);
    for (auto *node : this->nodes_) {
      node->on_disconnected();
    }
    // Continuations leave the backend's event-drain stack first.
    this->defer([this]() { this->disconnect_callbacks_.call(); });
  } else {
    if (cancelled) {
      // status carries the refusal code when the teardown settled
      // synchronously; 0 on a backend-completed cancel.
      ESP_LOGD(TAG, "[%s] Connect attempt cancelled, status=%d", this->address_str_, error);
    } else {
      ESP_LOGW(TAG, "[%s] Connect failed, status=%d", this->address_str_, error);
      this->backoff_.register_failure(this->address_str_);
    }
    this->defer([this]() { this->connect_failed_callbacks_.call(); });
  }
}

void BLEClient::on_service_discovery_done(int error) {
  if (this->state_ != State::STATE_DISCOVERING || this->cancel_requested_) {
    // Raced a teardown; the terminal report settles the link.
    ESP_LOGD(TAG, "[%s] Discovery completed during teardown, ignoring", this->address_str_);
    this->backend_->release_services();
    return;
  }
  if (error != 0) {
    ESP_LOGW(TAG, "[%s] Service discovery failed, status=%d", this->address_str_, error);
    this->backoff_.register_failure(this->address_str_);
    // The teardown is deliberate: do not charge the backoff again for its
    // connection report.
    this->disconnect();
    return;
  }
  if (!this->nodes_.empty() && this->backend_->get_service_table().service_count == 0) {
    // A real GATT peer always exposes at least GAP/GATT: fail the discovery
    // before CONNECTED so the teardown resolves through connect_failed,
    // never a spurious on_disconnect.
    ESP_LOGW(TAG, "[%s] Service table is empty; treating as failed discovery", this->address_str_);
    this->backend_->release_services();
    this->backoff_.register_failure(this->address_str_);
    this->disconnect();
    return;
  }
  // CONNECTED before the fan-out so nodes may consult connected() from
  // their own on_connected().
  this->state_ = State::STATE_CONNECTED;
  for (auto *node : this->nodes_) {
    node->on_connected();
    if (this->state_ != State::STATE_CONNECTED || this->cancel_requested_) {
      // A node tore the link down mid-fan-out: on_disconnect fires with no
      // preceding on_connect, so leave a trace of why.
      ESP_LOGW(TAG, "[%s] A node aborted the connection during setup", this->address_str_);
      this->backend_->release_services();
      return;
    }
  }
  this->backend_->release_services();
  this->backoff_.reset();
  ESP_LOGI(TAG, "[%s] Connected", this->address_str_);
  this->defer([this]() {
    // The link can drop in the same event drain; the disconnect callbacks settle the waiters then
    if (this->connected())
      this->connect_callbacks_.call();
  });
}

GattCharacteristicRef BLEClient::find_gatt_characteristic(const ble_device_base::ESPBTUUID &service,
                                                          const ble_device_base::ESPBTUUID &chr) {
  const auto table = this->backend_->get_service_table();
  const auto *svc = ble_device_base::find_service(table, service);
  const auto *found = svc == nullptr ? nullptr : ble_device_base::find_characteristic(table, *svc, chr);
  if (found == nullptr)
    return {};
  return {found->value_handle, found->properties};
}

uint16_t BLEClient::find_gatt_cccd(uint16_t handle) {
  const auto table = this->backend_->get_service_table();
  for (uint16_t i = 0; i < table.characteristic_count; i++) {
    if (table.characteristics[i].value_handle == handle)
      return ble_device_base::find_cccd(table, table.characteristics[i]);
  }
  return 0;
}

int BLEClient::submit_write_(WriteType type, uint16_t handle, const uint8_t *data, uint16_t len,
                             const BLEClientNode *writer) {
  if (!this->connected())
    return ble_device_base::GATT_ERR_NOT_CONNECTED;
  if (!this->settling_ && this->pending_writes_ == nullptr && !this->backend_->op_in_flight())
    return this->start_write_(type, handle, data, len, writer);
  uint8_t count = 0;
  PendingWrite **tail = &this->pending_writes_;
  for (; *tail != nullptr; tail = &(*tail)->next)
    count++;
  if (count == MAX_PENDING_WRITES) {
    ESP_LOGW(TAG, "[%s] %u writes already waiting, dropping one for handle 0x%04x", this->address_str_, count, handle);
    return ble_device_base::GATT_ERR_NO_MEMORY;
  }
  auto *write = RAMAllocator<PendingWrite>().allocate(1, sizeof(PendingWrite) + len);
  if (write == nullptr)
    return ble_device_base::GATT_ERR_NO_MEMORY;
  *write = {nullptr, writer, handle, len, type};
  memcpy(write->data(), data, len);
  *tail = write;
  return 0;
}

int BLEClient::start_write_(WriteType type, uint16_t handle, const uint8_t *data, uint16_t len,
                            const BLEClientNode *writer) {
  // Set first: a write without response can complete inside the call.
  this->op_writer_ = writer;
  if (type == WriteType::WRITE_TYPE_DESCRIPTOR)
    return this->backend_->write_descriptor(handle, data, len);
  return this->backend_->write_characteristic(handle, data, len, type == WriteType::WRITE_TYPE_REQUEST);
}

RAMUniquePtr<BLEClient::PendingWrite> BLEClient::pop_write_() {
  RAMUniquePtr<PendingWrite> write(this->pending_writes_);
  if (write)
    this->pending_writes_ = write->next;
  return write;
}

void BLEClient::start_next_write_() {
  // A result delivered from inside this loop ends up here again; the outer loop goes on.
  if (this->settling_)
    return;
  this->settling_ = true;
  while (this->connected() && !this->backend_->op_in_flight()) {
    auto write = this->pop_write_();
    if (!write)
      break;
    int error = this->start_write_(write->type, write->handle, write->data(), write->len, write->writer);
    if (error != 0)
      this->on_write_result(write->handle, error);
  }
  this->settling_ = false;
}

void BLEClient::on_write_result(uint16_t handle, int error) {
  if (error != 0) {
    // Breadcrumb even when no node claims the handle.
    ESP_LOGD(TAG, "[%s] Write on handle 0x%04x completed with status %d", this->address_str_, handle, error);
  }
  // Writes made from the callbacks wait, so op_writer_ stays valid for every node.
  const bool nested = std::exchange(this->settling_, true);
  for (auto *node : this->nodes_) {
    node->on_write_result(handle, error);
  }
  this->settling_ = nested;
  this->start_next_write_();
}

void BLEClient::on_read_result(uint16_t handle, const uint8_t *data, uint16_t len, int error) {
  if (error != 0) {
    // Breadcrumb even when no node claims the handle.
    ESP_LOGD(TAG, "[%s] Read on handle 0x%04x completed with status %d", this->address_str_, handle, error);
  }
  // data can be the backend's write buffer too, so writes made from the callbacks wait.
  const bool nested = std::exchange(this->settling_, true);
  for (auto *node : this->nodes_) {
    node->on_read_result(handle, data, len, error);
  }
  this->settling_ = nested;
  this->start_next_write_();
}

void BLEClient::on_notify_data(uint16_t handle, const uint8_t *data, uint16_t len) {
  // Every node sees every notification and filters by handle (legacy parity).
  for (auto *node : this->nodes_) {
    node->on_notify(handle, data, len);
  }
}

void BLEClient::on_notify_state(uint16_t handle, bool enabled, int error) {
  if (error != 0) {
    ESP_LOGW(TAG, "[%s] Notify %s on handle 0x%04x failed, status=%d", this->address_str_,
             enabled ? "enable" : "disable", handle, error);
  }
  for (auto *node : this->nodes_) {
    node->on_notify_state(handle, enabled, error);
  }
}

void BLEClient::on_pairing_result(int status) {
  if (status != 0) {
    ESP_LOGW(TAG, "[%s] Pairing failed, status=%d", this->address_str_, status);
  } else {
    ESP_LOGI(TAG, "[%s] Paired", this->address_str_);
  }
  for (auto *node : this->nodes_) {
    node->on_pairing_result(status);
  }
}

void BLEClient::dump_config() {
  ESP_LOGCONFIG(TAG,
                "BLE Client:\n"
                "  Address: %s\n"
                "  Auto connect: %s",
                this->address_str_, YESNO(this->auto_connect_));
  if (this->enabled && this->state_ == State::STATE_IDLE) {
    ESP_LOGCONFIG(TAG, "  Waiting for an advertisement from the device");
  }
}

}  // namespace esphome::ble_client

#endif  // USE_BLE_CLIENT_GATT_NODES && !USE_BLE_CLIENT_LEGACY_ENGINE
