#ifdef USE_HOST
#include <gtest/gtest.h>

#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstddef>
#include <initializer_list>
#include <memory>
#include <new>
#include <vector>

#include "esphome/components/api/api_connection.h"
#include "esphome/components/api/api_pb2.h"
#include "esphome/components/api/api_server.h"
#include "esphome/components/api/entity_iterator.h"
#include "esphome/components/api/user_services.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#ifdef USE_CAMERA
#include "esphome/components/camera/camera.h"
#endif
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/socket/socket.h"
#include "esphome/core/application.h"

#include "common.h"

namespace esphome::api::testing {

// Far above the number of steps any test here needs
static constexpr size_t BIG_BUDGET = 1000;

// Records the order the iterator offers services in
class StubService final : public UserServiceDescriptor {
 public:
  StubService(uint32_t key, std::vector<uint32_t> *offered) : UserServiceDescriptor(key), offered_(offered) {}
  ListEntitiesServicesResponse encode_list_service_response() override {
    this->offered_->push_back(this->key_);
    return {};
  }
  bool execute_service(const ExecuteServiceRequest & /*req*/, uint32_t /*action_call_id*/,
                       bool /*return_response*/) override {
    return false;
  }

 protected:
  std::vector<uint32_t> *offered_;
};

class EntityIteratorTest : public ::testing::Test {
 protected:
  void connect_(std::initializer_list<UserServiceDescriptor *> services) {
    int device_fd = -1;
    ASSERT_NO_FATAL_FAILURE(open_loopback_pair(device_fd, this->client_fd_));
    this->server_.initialize_user_services(services);
    this->conn_ = std::make_unique<APIConnection>(std::make_unique<socket::Socket>(device_fd), &this->server_);
    this->conn_->start();
  }
  void TearDown() override {
    this->conn_.reset();
    if (this->client_fd_ >= 0)
      ::close(this->client_fd_);
    global_api_server = nullptr;
  }
  // The entities the test __init__.py adds to the App lists, constructed in place once, as setup() never runs
  static void SetUpTestSuite() {
    new (app_lists::APP_BINARY_SENSOR_LIST[0]) binary_sensor::BinarySensor();
    new (app_lists::APP_SENSOR_LIST[0]) sensor::Sensor();
    new (app_lists::APP_SENSOR_LIST[1]) sensor::Sensor();
    app_lists::APP_SENSOR_LIST[1]->set_internal(true);
  }

  // Flushes the batch and returns the type of each plaintext frame the client receives
  std::vector<uint16_t> sent_types_() {
    this->conn_->process_batch_();
    std::vector<uint8_t> data;
    uint8_t chunk[512];
    pollfd pfd{this->client_fd_, POLLIN, 0};
    while (::poll(&pfd, 1, 100) > 0) {
      ssize_t n = ::recv(this->client_fd_, chunk, sizeof(chunk), MSG_DONTWAIT);
      if (n <= 0)
        break;
      data.insert(data.end(), chunk, chunk + n);
    }
    std::vector<uint16_t> types;
    size_t pos = 0;
    auto varint = [&]() {
      uint32_t value = 0;
      for (uint8_t shift = 0; pos < data.size(); shift += 7) {
        uint8_t byte = data[pos++];
        value |= static_cast<uint32_t>(byte & 0x7F) << shift;
        if ((byte & 0x80) == 0)
          break;
      }
      return value;
    };
    while (pos < data.size()) {
      EXPECT_EQ(data[pos++], 0);
      uint32_t size = varint();
      types.push_back(static_cast<uint16_t>(varint()));
      pos += size;
    }
    return types;
  }
  // A connection being removed refuses every direct send
  void refuse_sends_(bool refuse) { this->conn_->flags_.remove = refuse; }

  APIServer server_;
  std::vector<uint32_t> offered_;
  StubService s0_{0, &offered_};
  StubService s1_{1, &offered_};
  StubService s2_{2, &offered_};
  StubService s3_{3, &offered_};
  StubService s4_{4, &offered_};
  StubService s5_{5, &offered_};
  StubService s6_{6, &offered_};
  std::unique_ptr<APIConnection> conn_;
  int client_fd_{-1};
};

TEST_F(EntityIteratorTest, ServicesYieldAfterEveryThird) {
  this->connect_({&this->s0_, &this->s1_, &this->s2_, &this->s3_, &this->s4_, &this->s5_, &this->s6_});
  EntityIterator it(this->conn_.get());
  it.begin(true);
  it.try_advance(BIG_BUDGET);
  EXPECT_EQ(this->offered_, (std::vector<uint32_t>{0, 1, 2}));
  EXPECT_FALSE(it.completed());
  it.try_advance(BIG_BUDGET);
  EXPECT_EQ(this->offered_, (std::vector<uint32_t>{0, 1, 2, 3, 4, 5}));
  EXPECT_FALSE(it.completed());
  it.try_advance(BIG_BUDGET);
  EXPECT_EQ(this->offered_, (std::vector<uint32_t>{0, 1, 2, 3, 4, 5, 6}));
  EXPECT_TRUE(it.completed());
}

TEST_F(EntityIteratorTest, RefusedServiceIsOfferedAgainNotSkipped) {
  this->connect_({&this->s0_, &this->s1_});
  EntityIterator it(this->conn_.get());
  it.begin(true);
  this->refuse_sends_(true);
  it.try_advance(BIG_BUDGET);
  EXPECT_EQ(this->offered_, (std::vector<uint32_t>{0}));
  EXPECT_FALSE(it.completed());
  this->refuse_sends_(false);
  it.try_advance(BIG_BUDGET);
  EXPECT_EQ(this->offered_, (std::vector<uint32_t>{0, 0, 1}));
  EXPECT_TRUE(it.completed());
}

TEST_F(EntityIteratorTest, InitialStatesSkipServices) {
  this->connect_({&this->s0_, &this->s1_});
  EntityIterator it(this->conn_.get());
  it.begin(false);
  it.try_advance(BIG_BUDGET);
  EXPECT_TRUE(this->offered_.empty());
  EXPECT_TRUE(it.completed());
}

TEST_F(EntityIteratorTest, ListsEachEntityAndSkipsInternalOnes) {
  this->connect_({});
  EntityIterator it(this->conn_.get());
  it.begin(true);
  it.try_advance(BIG_BUDGET);
  EXPECT_TRUE(it.completed());
  std::vector<uint16_t> expected{ListEntitiesBinarySensorResponse::MESSAGE_TYPE,
                                 ListEntitiesSensorResponse::MESSAGE_TYPE};
#ifdef USE_CAMERA
  // The camera test's stub camera outlives its suite when both run in one binary
  if (const auto *cam = camera::Camera::instance(); cam != nullptr && !cam->is_internal())
    expected.push_back(ListEntitiesCameraResponse::MESSAGE_TYPE);
#endif
  expected.push_back(ListEntitiesDoneResponse::MESSAGE_TYPE);
  EXPECT_EQ(this->sent_types_(), expected);
}

TEST_F(EntityIteratorTest, SendsEachStateAndSkipsInternalOnes) {
  this->connect_({});
  EntityIterator it(this->conn_.get());
  it.begin(false);
  it.try_advance(BIG_BUDGET);
  EXPECT_TRUE(it.completed());
  EXPECT_EQ(this->sent_types_(),
            (std::vector<uint16_t>{BinarySensorStateResponse::MESSAGE_TYPE, SensorStateResponse::MESSAGE_TYPE}));
}

}  // namespace esphome::api::testing
#endif  // USE_HOST
