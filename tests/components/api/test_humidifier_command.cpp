#include "esphome/core/defines.h"
#if defined(USE_HOST) && defined(USE_HUMIDIFIER)
#include <gtest/gtest.h>

#include <unistd.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <vector>

#include "esphome/components/api/api_connection.h"
#include "esphome/components/api/api_pb2.h"
#include "esphome/components/api/api_server.h"
#include "esphome/components/socket/socket.h"
#include "esphome/core/application.h"

#include "api_test_humidifier.h"
#include "api_test_peer.h"

namespace esphome::api::testing {

static constexpr uint32_t HUMIDIFIER_KEY = 0x2001;
// Built before any test runs, as other suites in this binary list every App entity; main.cpp's setup() never runs
static APITestHumidifier *const HUMIDIFIER = new (app_lists::APP_HUMIDIFIER_LIST[0]) APITestHumidifier(HUMIDIFIER_KEY);

// Builds a HumidifierCommandRequest the way a client encodes it: fields at their default are left out
class CommandBytes {
 public:
  CommandBytes() {
    this->bytes_.push_back(proto_tag(1, WIRE_TYPE_FIXED32));
    this->fixed32_(HUMIDIFIER_KEY);
  }
  CommandBytes &state(bool on) {
    this->flag_(2);
    if (on)
      this->flag_(3);
    return *this;
  }
  CommandBytes &target(float value) {
    this->flag_(4);
    if (value != 0.0f) {
      uint32_t raw;
      std::memcpy(&raw, &value, sizeof(raw));
      this->bytes_.push_back(proto_tag(5, WIRE_TYPE_FIXED32));
      this->fixed32_(raw);
    }
    return *this;
  }
  CommandBytes &mode(const char *name) {
    this->flag_(6);
    this->bytes_.push_back(proto_tag(7, WIRE_TYPE_LENGTH_DELIMITED));
    this->bytes_.push_back(static_cast<uint8_t>(std::strlen(name)));
    this->bytes_.insert(this->bytes_.end(), name, name + std::strlen(name));
    return *this;
  }
  const std::vector<uint8_t> &bytes() const { return this->bytes_; }

 protected:
  void flag_(uint32_t field) {
    this->bytes_.push_back(proto_tag(field, WIRE_TYPE_VARINT));
    this->bytes_.push_back(1);
  }
  void fixed32_(uint32_t value) {
    for (int i = 0; i < 4; i++)
      this->bytes_.push_back(static_cast<uint8_t>(value >> (8 * i)));
  }
  std::vector<uint8_t> bytes_;
};

class HumidifierCommandTest : public ::testing::Test {
 protected:
  void SetUp() override {
    // A fresh entity for each test
    HUMIDIFIER->~APITestHumidifier();
    this->humidifier_ = new (HUMIDIFIER) APITestHumidifier(HUMIDIFIER_KEY);
    this->conn_ = APITestPeer::make(this->server_, true, false, &this->client_fd_);
    ASSERT_NE(this->conn_, nullptr);
  }
  void TearDown() override {
    this->conn_.reset();
    if (this->client_fd_ >= 0)
      ::close(this->client_fd_);
    global_api_server = nullptr;
  }

  void receive_(const CommandBytes &command) {
    APITestPeer::receive(*this->conn_, HumidifierCommandRequest::MESSAGE_TYPE, command.bytes().data(),
                         command.bytes().size());
  }

  // Sends the entity's state and returns its missing_state field, which is false when left out; -1 when no state
  // frame for this entity arrived
  int sent_missing_state_() {
    APITestPeer::send_now(*this->conn_, this->humidifier_, HumidifierStateResponse::MESSAGE_TYPE);
    int missing = -1;
    read_frames(this->client_fd_, [&](uint16_t type, const uint8_t *data, size_t size) {
      if (type != HumidifierStateResponse::MESSAGE_TYPE)
        return;
      struct Fields {
        uint32_t key{0};
        int missing_state{0};
      } fields;
      ProtoDecodableMessage::decode_fields(
          &fields, data, size, [](void *out, uint32_t tag, const uint8_t * /*data*/, proto_varint_value_t scalar) {
            auto *f = static_cast<Fields *>(out);
            if (tag == proto_tag(1, WIRE_TYPE_FIXED32))
              f->key = static_cast<uint32_t>(scalar);
            if (tag == proto_tag(8, WIRE_TYPE_VARINT))
              f->missing_state = scalar != 0;
          });
      if (fields.key == HUMIDIFIER_KEY)
        missing = fields.missing_state;
    });
    return missing;
  }

  APIServer server_;
  APITestHumidifier *humidifier_{nullptr};
  std::unique_ptr<APIConnection> conn_;
  int client_fd_{-1};
};

TEST_F(HumidifierCommandTest, ExplicitOffAndZeroTargetReachControl) {
  this->receive_(CommandBytes().state(false).target(0));
  ASSERT_EQ(this->humidifier_->requests, 1);
  const auto &command = this->humidifier_->last_command;
  ASSERT_TRUE(command.on.has_value());
  EXPECT_FALSE(*command.on);
  ASSERT_TRUE(command.target_humidity.has_value());
  EXPECT_EQ(*command.target_humidity, 0.0f);
  EXPECT_FALSE(command.mode.has_value());
}

TEST_F(HumidifierCommandTest, KnownModeReachesControlAsItsIndex) {
  this->receive_(CommandBytes().mode("Turbo"));
  ASSERT_EQ(this->humidifier_->requests, 1);
  const auto &command = this->humidifier_->last_command;
  ASSERT_TRUE(command.mode.has_value());
  EXPECT_EQ(*command.mode, 1);
  EXPECT_FALSE(command.on.has_value());
  EXPECT_FALSE(command.target_humidity.has_value());
}

TEST_F(HumidifierCommandTest, UnknownModeRejectsTheWholeCommand) {
  this->receive_(CommandBytes().state(true).target(50).mode("Boost"));
  EXPECT_EQ(this->humidifier_->requests, 0);
}

TEST_F(HumidifierCommandTest, StateIsMissingUntilPowerIsConfirmed) {
  EXPECT_EQ(this->sent_missing_state_(), 1);
  humidifier::HumidifierCommand state;
  state.on = false;
  this->humidifier_->publish_confirmed_state(state);
  EXPECT_EQ(this->sent_missing_state_(), 0);
}

}  // namespace esphome::api::testing
#endif
