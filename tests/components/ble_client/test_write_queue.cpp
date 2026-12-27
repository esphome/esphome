#include "esphome/core/defines.h"
#ifdef USE_BLE_GATT_CLIENT_STUB_BACKEND

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

#include "esphome/components/ble_client/ble_client_gatt.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::ble_client::testing {

static constexpr uint16_t HANDLE_A = 0x10;
static constexpr uint16_t HANDLE_B = 0x20;
static constexpr int GATT_BUSY = 149;

// One operation at a time, like BTstack. A write without response completes inside the call.
class FakeBackend : public bluetooth_connection::StubGattBackend {
 public:
  int connect(uint64_t address, uint8_t addr_type) override { return 0; }
  int gatt_disconnect() override { return 0; }
  int discover_services() override { return 0; }
  bool op_in_flight() const override { return this->busy; }
  ble_device_base::GattServiceTable get_service_table() override { return {&this->service, nullptr, nullptr, 1, 0, 0}; }
  int read_characteristic(uint16_t handle) override { return this->begin("read", handle, nullptr, 0); }
  int write_descriptor(uint16_t handle, const uint8_t *data, uint16_t len) override {
    return this->begin("desc", handle, data, len);
  }
  int write_characteristic(uint16_t handle, const uint8_t *data, uint16_t len, bool response) override {
    int error = this->begin(response ? "write" : "command", handle, data, len);
    if (error == 0 && !response)
      this->finish_write(0);
    return error;
  }

  int begin(const char *kind, uint16_t handle, const uint8_t *data, uint16_t len) {
    if (this->busy)
      return GATT_BUSY;
    if (this->next_error != 0)
      return std::exchange(this->next_error, 0);
    this->busy = true;
    this->handle = handle;
    this->log.push_back(std::string(kind) + ":" + std::string(data, data + len));
    return 0;
  }
  void finish_write(int error) {
    this->busy = false;
    this->client->on_write_result(this->handle, error);
  }
  void finish_read() {
    this->busy = false;
    this->client->on_read_result(this->handle, nullptr, 0, 0);
  }

  ble_device_base::GattService service{};
  BLEClient *client{nullptr};
  std::vector<std::string> log;
  uint16_t handle{0};
  int next_error{0};
  bool busy{false};
};

struct Node : public BLEClientNode {
  void on_write_result(uint16_t handle, int error) override {
    this->handles.push_back(handle);
    if (this->parent()->is_result_for(this))
      this->own_errors.push_back(error);
    if (!this->follow_up.empty())
      this->write(HANDLE_B, std::exchange(this->follow_up, {}), false);
  }
  void on_read_result(uint16_t handle, const uint8_t *data, uint16_t len, int error) override {
    if (!this->follow_up.empty())
      this->write(HANDLE_B, std::exchange(this->follow_up, {}));
    this->log_size_after_read = this->backend_log->size();
  }
  void on_disconnected() override { this->disconnects++; }
  int write(uint16_t handle, const std::string &text, bool response = true) {
    return this->parent()->write_characteristic(handle, reinterpret_cast<const uint8_t *>(text.data()), text.size(),
                                                response, this);
  }

  std::vector<uint16_t> handles;
  std::vector<int> own_errors;
  std::string follow_up;  // written from the next result callback
  std::vector<std::string> *backend_log{nullptr};
  size_t log_size_after_read{0};
  int disconnects{0};
};

class WriteQueueTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->backend_.client = &this->client_;
    this->client_.set_backend(&this->backend_);
    this->first_.backend_log = &this->backend_.log;
    this->second_.backend_log = &this->backend_.log;
    this->client_.register_gatt_node(&this->first_);
    this->client_.register_gatt_node(&this->second_);
    this->link_up();
  }
  void TearDown() override {
    this->link_down();
    // Run the client's deferred callbacks while it still exists; the scheduler is shared by the whole test binary.
    App.scheduler.call(millis());
  }
  void link_up() {
    this->client_.connect();
    this->client_.on_connection_state(true, 23, 0);
    this->client_.on_service_discovery_done(0);
    ASSERT_TRUE(this->client_.connected());
  }
  void link_down() {
    this->backend_.busy = false;
    this->client_.on_connection_state(false, 0, 0x13);
  }

  FakeBackend backend_;
  BLEClient client_;
  Node first_;
  Node second_;
};

using Log = std::vector<std::string>;

TEST_F(WriteQueueTest, WritesToOneCharacteristicGoOutInOrderAndResolveTheirOwnWriter) {
  EXPECT_EQ(this->first_.write(HANDLE_A, "1"), 0);
  EXPECT_EQ(this->second_.write(HANDLE_A, "2"), 0);
  EXPECT_EQ(this->first_.write(HANDLE_A, "3"), 0);
  EXPECT_EQ(this->backend_.log, (Log{"write:1"}));

  this->backend_.finish_write(0);
  EXPECT_EQ(this->backend_.log, (Log{"write:1", "write:2"}));
  EXPECT_EQ(this->first_.own_errors, (std::vector<int>{0}));
  EXPECT_TRUE(this->second_.own_errors.empty());

  this->backend_.finish_write(5);
  EXPECT_EQ(this->second_.own_errors, (std::vector<int>{5}));
  this->backend_.finish_write(0);
  EXPECT_EQ(this->backend_.log, (Log{"write:1", "write:2", "write:3"}));
  EXPECT_EQ(this->first_.own_errors, (std::vector<int>{0, 0}));
  // Every node still sees every result.
  EXPECT_EQ(this->first_.handles.size(), 3u);
  EXPECT_EQ(this->second_.handles.size(), 3u);
}

TEST_F(WriteQueueTest, WritesWithoutResponseKeepTheirPlaceAndDrainTogether) {
  this->first_.write(HANDLE_A, "1");
  this->second_.write(HANDLE_B, "2", false);
  this->first_.write(HANDLE_B, "3", false);
  this->second_.write(HANDLE_A, "4");
  EXPECT_EQ(this->backend_.log.size(), 1u);
  this->backend_.finish_write(0);
  EXPECT_EQ(this->backend_.log, (Log{"write:1", "command:2", "command:3", "write:4"}));
  EXPECT_EQ(this->first_.own_errors.size(), 2u);
  EXPECT_EQ(this->second_.own_errors.size(), 1u);
}

TEST_F(WriteQueueTest, WaitsForDescriptorWritesAndReadsOfOtherNodes) {
  const uint8_t enable[] = {'n'};
  EXPECT_EQ(this->client_.write_descriptor(HANDLE_B, enable, sizeof(enable)), 0);
  EXPECT_EQ(this->first_.write(HANDLE_A, "1"), 0);
  this->backend_.finish_write(0);
  EXPECT_TRUE(this->first_.own_errors.empty());
  EXPECT_EQ(this->backend_.log, (Log{"desc:n", "write:1"}));
  this->backend_.finish_write(0);

  EXPECT_EQ(this->client_.read_characteristic(HANDLE_B), 0);
  EXPECT_EQ(this->client_.read_characteristic(HANDLE_B), GATT_BUSY);
  EXPECT_EQ(this->first_.write(HANDLE_A, "2"), 0);
  EXPECT_EQ(this->client_.write_descriptor(HANDLE_B, enable, sizeof(enable)), 0);
  this->backend_.finish_read();
  this->backend_.finish_write(0);
  EXPECT_EQ(this->backend_.log, (Log{"desc:n", "write:1", "read:", "write:2", "desc:n"}));
}

TEST_F(WriteQueueTest, WriteFromAResultCallbackWaitsUntilEveryNodeHasTheResult) {
  // The follow-up completes inside its call, so starting it at once would change the owner seen by second_.
  this->first_.follow_up = "f";
  this->second_.write(HANDLE_A, "1");
  this->backend_.finish_write(0);
  EXPECT_EQ(this->backend_.log, (Log{"write:1", "command:f"}));
  EXPECT_EQ(this->second_.own_errors.size(), 1u);
  EXPECT_EQ(this->first_.own_errors.size(), 1u);
  EXPECT_EQ(this->second_.handles, (std::vector<uint16_t>{HANDLE_A, HANDLE_B}));

  this->client_.read_characteristic(HANDLE_A);
  this->first_.follow_up = "g";
  this->backend_.finish_read();
  EXPECT_EQ(this->second_.log_size_after_read, 3u);
  EXPECT_EQ(this->backend_.log.back(), "write:g");
}

TEST_F(WriteQueueTest, RefusedWriteReportsItsErrorAndTheNextOneGoesOut) {
  this->first_.write(HANDLE_A, "1");
  this->second_.write(HANDLE_A, "2");
  this->first_.write(HANDLE_A, "3");
  this->backend_.next_error = 13;
  this->backend_.finish_write(0);
  EXPECT_EQ(this->second_.own_errors, (std::vector<int>{13}));
  EXPECT_EQ(this->backend_.log, (Log{"write:1", "write:3"}));
}

TEST_F(WriteQueueTest, FullQueueRefusesTheNewWriteOnly) {
  for (int i = 0; i < 9; i++)
    EXPECT_EQ(this->first_.write(HANDLE_A, std::string(1, static_cast<char>('0' + i))), 0);
  EXPECT_EQ(this->second_.write(HANDLE_A, "x"), ble_device_base::GATT_ERR_NO_MEMORY);
  for (int i = 0; i < 9; i++)
    this->backend_.finish_write(0);
  EXPECT_EQ(this->backend_.log.size(), 9u);
  EXPECT_EQ(this->first_.own_errors.size(), 9u);
  EXPECT_EQ(this->second_.write(HANDLE_A, "y"), 0);
  EXPECT_EQ(this->backend_.log.back(), "write:y");
}

TEST_F(WriteQueueTest, LostLinkDropsWaitingWritesAndTheNextConnectionStartsClean) {
  this->first_.write(HANDLE_A, "1");
  this->second_.write(HANDLE_A, "2");
  this->link_down();
  EXPECT_EQ(this->second_.disconnects, 1);
  EXPECT_EQ(this->first_.write(HANDLE_A, "3"), ble_device_base::GATT_ERR_NOT_CONNECTED);

  this->link_up();
  EXPECT_EQ(this->backend_.log, (Log{"write:1"}));
  EXPECT_EQ(this->first_.write(HANDLE_A, "4"), 0);
  this->backend_.finish_write(0);
  EXPECT_EQ(this->backend_.log, (Log{"write:1", "write:4"}));
  EXPECT_TRUE(this->second_.own_errors.empty());
}

TEST_F(WriteQueueTest, RequestedDisconnectHoldsWaitingWritesBack) {
  this->first_.write(HANDLE_A, "1");
  this->second_.write(HANDLE_A, "2");
  this->client_.disconnect();
  this->backend_.finish_write(0);
  EXPECT_EQ(this->backend_.log, (Log{"write:1"}));
}

}  // namespace esphome::ble_client::testing

#endif  // USE_BLE_GATT_CLIENT_STUB_BACKEND
