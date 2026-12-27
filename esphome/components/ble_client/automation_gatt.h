// Neutral twins of the shared ble_client automations. Class names, namespace,
// and codegen-visible signatures are IDENTICAL to automation.h so generated
// main.cpp compiles against whichever engine the build gates in; only the
// internals differ (client callbacks and the neutral node interface instead
// of raw gattc events). The Bluedroid-security automations (passkey, numeric
// comparison, remove bond) have no neutral equivalent and stay esp32-only.

#pragma once

#include "esphome/core/defines.h"

#if defined(USE_BLE_CLIENT_GATT_NODES) && !defined(USE_BLE_CLIENT_LEGACY_ENGINE)

#include <tuple>

#include "ble_client_gatt.h"
#include "esphome/core/automation.h"

namespace esphome::ble_client {

template<typename... Ts> class BLEClientConnectAction final : public Action<Ts...> {
 public:
  BLEClientConnectAction(BLEClient *ble_client) {
    ble_client_ = ble_client;
    ble_client->add_on_connect_callback([this]() {
      // An earlier on_connect callback may have disconnected; the idle callback then ends the chain
      if (this->num_running_ != 0 && this->ble_client_->connected())
        this->play_next_tuple_(this->var_);
    });
    // Ends the wait before any on_disconnect automation can start this action again.
    ble_client->add_on_idle_callback([this]() {
      if (this->num_running_ != 0)
        this->stop_complex();
    });
  }

  // not used since we override play_complex_
  void play(const Ts &...x) override {}

  void play_complex(const Ts &...x) override {
    // it makes no sense to have multiple instances of this running at the
    // same time; cancel a re-trigger while still running.
    if (this->num_running_ != 0) {
      this->stop_complex();
      return;
    }
    this->num_running_++;
    if (this->ble_client_->connected()) {
      this->play_next_(x...);
    } else {
      this->var_ = std::make_tuple(x...);
      // No-op while already connecting; the callback resolves the wait.
      this->ble_client_->connect();
    }
  }

 private:
  BLEClient *ble_client_;
  std::tuple<Ts...> var_{};
};

template<typename... Ts> class BLEClientDisconnectAction final : public Action<Ts...> {
 public:
  BLEClientDisconnectAction(BLEClient *ble_client) {
    ble_client_ = ble_client;
    // A completed teardown and a cancelled connect attempt both end the waits. Only the waits of this link are
    // counted, so one started by an on_disconnect automation is left for its own teardown.
    ble_client->add_on_idle_callback([this]() {
      const int waits = this->num_running_;
      if (waits == 0)
        return;
      // Deferred twice to continue after on_disconnect, as on ESP32: callbacks deferred together have no fixed order.
      this->ble_client_->run_later([this, waits]() {
        this->ble_client_->run_later([this, waits]() {
          for (int i = 0; i < waits && this->num_running_ != 0; i++)
            this->play_next_tuple_(this->var_);
        });
      });
    });
  }

  // not used since we override play_complex_
  void play(const Ts &...x) override {}

  void play_complex(const Ts &...x) override {
    this->num_running_++;
    if (this->ble_client_->idle()) {
      this->play_next_(x...);
    } else {
      this->var_ = std::make_tuple(x...);
      this->ble_client_->disconnect();
    }
  }

 private:
  BLEClient *ble_client_;
  std::tuple<Ts...> var_{};
};

}  // namespace esphome::ble_client

#endif  // USE_BLE_CLIENT_GATT_NODES && !USE_BLE_CLIENT_LEGACY_ENGINE
