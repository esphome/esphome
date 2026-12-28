#include <gtest/gtest.h>

#include <string>

#include "esphome/components/mqtt/mqtt_operation_queue.h"

namespace esphome::mqtt::testing {

class OperationQueueTest : public ::testing::Test {
 protected:
  static constexpr uint8_t CAPACITY = 3;
  void SetUp() override { this->queue_.set_buffer(this->buffer_); }

  bool push(const char *topic, const char *payload) {
    QueuedOperation operation{};
    operation.type = MQTT_QUEUE_TYPE_PUBLISH;
    operation.qos = 2;
    operation.retain = 1;
    if (this->queue_.full() || !operation.set_data(topic, payload, strlen(payload)))
      return false;
    return this->queue_.push(operation);
  }
  // Takes the oldest operation as "topic=payload", or "" when the queue is empty.
  std::string take() {
    QueuedOperation operation;
    if (!this->queue_.front(operation))
      return "";
    EXPECT_EQ(operation.type, MQTT_QUEUE_TYPE_PUBLISH);
    EXPECT_EQ(operation.qos, 2);
    EXPECT_EQ(operation.retain, 1);
    std::string text = std::string(operation.topic) + "=" + std::string(operation.payload, operation.payload_len);
    operation.release();
    this->queue_.pop();
    return text;
  }

  alignas(QueuedOperation) uint32_t buffer_[OperationQueue<CAPACITY>::BUFFER_WORDS]{};
  OperationQueue<CAPACITY> queue_;
};

TEST_F(OperationQueueTest, KeepsOrderAcrossTheWrap) {
  for (int round = 0; round < 5; round++) {
    EXPECT_TRUE(this->push("a", "1"));
    EXPECT_TRUE(this->push("b", "22"));
    EXPECT_EQ(this->take(), "a=1");
    EXPECT_EQ(this->take(), "b=22");
    EXPECT_EQ(this->take(), "");
  }
}

TEST_F(OperationQueueTest, HoldsCapacityCountingTheOneBeingSent) {
  EXPECT_TRUE(this->push("a", "1"));
  EXPECT_TRUE(this->push("b", "2"));
  EXPECT_TRUE(this->push("c", "3"));
  EXPECT_FALSE(this->push("d", "4"));
  QueuedOperation sending;
  ASSERT_TRUE(this->queue_.front(sending));
  EXPECT_TRUE(this->queue_.full());
  EXPECT_EQ(this->take(), "a=1");
  EXPECT_TRUE(this->push("d", "4"));
  EXPECT_EQ(this->take(), "b=2");
  EXPECT_EQ(this->take(), "c=3");
  EXPECT_EQ(this->take(), "d=4");
}

TEST_F(OperationQueueTest, EmptyAndOversizedPayloads) {
  QueuedOperation operation{};
  EXPECT_FALSE(operation.set_data("t", "x", 65536));
  ASSERT_TRUE(operation.set_data("t", nullptr, 0));
  EXPECT_EQ(operation.payload, nullptr);
  EXPECT_EQ(operation.payload_len, 0);
  operation.release();
}

}  // namespace esphome::mqtt::testing
