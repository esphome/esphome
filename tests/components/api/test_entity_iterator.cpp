#ifdef USE_HOST
#include <gtest/gtest.h>

#include <unistd.h>

#include <cstddef>
#include <initializer_list>
#include <memory>
#include <vector>

#include "esphome/components/api/api_connection.h"
#include "esphome/components/api/api_pb2.h"
#include "esphome/components/api/api_server.h"
#include "esphome/components/api/entity_iterator.h"
#include "esphome/components/api/user_services.h"
#include "esphome/components/socket/socket.h"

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

}  // namespace esphome::api::testing
#endif  // USE_HOST
