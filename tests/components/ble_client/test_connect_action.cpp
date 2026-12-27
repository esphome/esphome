#include "esphome/core/defines.h"
#ifdef USE_BLE_GATT_CLIENT_STUB_BACKEND

#include <gtest/gtest.h>

#include "esphome/components/ble_client/automation_gatt.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::ble_client::testing {

class ConnectBackend : public bluetooth_connection::StubGattBackend {
 public:
  int connect(uint64_t address, uint8_t addr_type) override {
    this->connects++;
    return this->connect_error;
  }
  int gatt_disconnect() override { return 0; }
  int discover_services() override { return 0; }

  int connects{0};
  int connect_error{0};
};

struct CountAction : public Action<> {
  void play() override { this->runs++; }
  int runs{0};
};

// ble_client.connect followed by one action.
struct ConnectChain {
  explicit ConnectChain(BLEClient *client) : connect(client) {
    this->actions.add_action(&this->connect);
    this->actions.add_action(&this->after);
  }
  void play() { this->actions.play(); }

  BLEClientConnectAction<> connect;
  CountAction after;
  ActionList<> actions;
};

class ConnectActionTest : public ::testing::Test {
 protected:
  void SetUp() override { this->client_.set_backend(&this->backend_); }
  void TearDown() override {
    this->client_.on_connection_state(false, 0, 0x13);
    this->reconnect_ = nullptr;
    this->loop();
  }
  // Runs deferred callbacks, as the main loop does after the backend's events.
  void loop() {
    App.scheduler.call(millis());
    App.scheduler.call(millis());
  }
  void link_up() {
    this->client_.on_connection_state(true, 23, 0);
    this->client_.on_service_discovery_done(0);
  }
  void link_down() { this->client_.on_connection_state(false, 0, 0x13); }

  ConnectBackend backend_;
  BLEClient client_;
  // Registered before the actions, as an on_disconnect trigger can be with more than one ble_client.
  bool registered_ = [this] {
    this->client_.add_on_disconnect_callback([this]() {
      this->continued_before_on_disconnect_ = this->after_disconnect_.runs;
      if (this->reconnect_ != nullptr)
        this->reconnect_->play();
      if (this->disconnect_again_)
        this->disconnect_actions_.play();
    });
    return true;
  }();
  ConnectChain *reconnect_{nullptr};
  ConnectChain first_{&this->client_};
  ConnectChain second_{&this->client_};
  BLEClientDisconnectAction<> disconnect_{&this->client_};
  CountAction after_disconnect_;
  ActionList<> disconnect_actions_;
  int continued_before_on_disconnect_{-1};
  bool disconnect_again_{false};  // on_disconnect also cancels its own reconnect
};

TEST_F(ConnectActionTest, WaitEndsWithItsLinkWhenOnDisconnectReconnectsWithAnotherAction) {
  this->reconnect_ = &this->second_;
  this->first_.play();
  // The link comes up and drops before the main loop runs the deferred callbacks.
  this->link_up();
  this->link_down();
  this->loop();
  EXPECT_EQ(this->backend_.connects, 2);

  this->link_up();
  this->loop();
  EXPECT_EQ(this->first_.after.runs, 0);
  EXPECT_EQ(this->second_.after.runs, 1);
}

TEST_F(ConnectActionTest, OnDisconnectCanStartTheSameActionAgain) {
  this->reconnect_ = &this->first_;
  this->first_.play();
  this->link_up();
  this->link_down();
  this->loop();
  EXPECT_EQ(this->backend_.connects, 2);

  this->link_up();
  this->loop();
  EXPECT_EQ(this->first_.after.runs, 1);
}

TEST_F(ConnectActionTest, FailedOrRefusedConnectEndsTheWait) {
  this->first_.play();
  this->link_down();
  this->loop();
  EXPECT_FALSE(this->first_.connect.is_running());

  this->backend_.connect_error = 12;
  this->first_.play();
  this->loop();
  EXPECT_FALSE(this->first_.connect.is_running());

  this->backend_.connect_error = 0;
  this->first_.play();
  this->link_up();
  this->loop();
  EXPECT_EQ(this->first_.after.runs, 1);
}

TEST_F(ConnectActionTest, DisconnectContinuesAfterATeardownAndACancelledAttempt) {
  this->disconnect_actions_.add_actions({&this->disconnect_, &this->after_disconnect_});

  this->client_.connect();
  this->link_up();
  this->loop();
  this->disconnect_actions_.play();
  this->loop();
  EXPECT_EQ(this->after_disconnect_.runs, 0);
  this->link_down();
  this->loop();
  EXPECT_EQ(this->continued_before_on_disconnect_, 0);  // on_disconnect runs first, as on ESP32
  EXPECT_EQ(this->after_disconnect_.runs, 1);

  this->client_.connect();
  this->disconnect_actions_.play();
  this->link_down();
  this->loop();
  EXPECT_EQ(this->after_disconnect_.runs, 2);

  this->disconnect_actions_.play();  // already idle
  EXPECT_EQ(this->after_disconnect_.runs, 3);
}

TEST_F(ConnectActionTest, EveryWaitOfADisconnectActionContinues) {
  this->disconnect_actions_.add_actions({&this->disconnect_, &this->after_disconnect_});
  this->client_.connect();
  this->link_up();
  this->loop();
  this->disconnect_actions_.play();
  this->disconnect_actions_.play();
  this->link_down();
  this->loop();
  EXPECT_EQ(this->after_disconnect_.runs, 2);
  EXPECT_FALSE(this->disconnect_.is_running());
}

TEST_F(ConnectActionTest, DisconnectStartedFromOnDisconnectWaitsForItsOwnTeardown) {
  this->disconnect_actions_.add_actions({&this->disconnect_, &this->after_disconnect_});
  this->client_.connect();
  this->link_up();
  this->loop();
  this->reconnect_ = &this->first_;
  this->disconnect_again_ = true;
  this->disconnect_actions_.play();
  this->link_down();
  this->loop();
  EXPECT_EQ(this->after_disconnect_.runs, 1);
  EXPECT_FALSE(this->client_.idle());

  this->link_down();
  this->loop();
  EXPECT_EQ(this->after_disconnect_.runs, 2);
}

}  // namespace esphome::ble_client::testing

#endif  // USE_BLE_GATT_CLIENT_STUB_BACKEND
