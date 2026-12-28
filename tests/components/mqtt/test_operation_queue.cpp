#include <gtest/gtest.h>

#include <cstring>
#include <initializer_list>
#include <string>

#include "esphome/components/mqtt/mqtt_operation_queue.h"

namespace esphome::mqtt::testing {

class OperationQueueTest : public ::testing::Test {
 protected:
  static constexpr uint8_t SLOTS = 4;
  void SetUp() override { this->queue_.set_buffer(this->buffer_); }

  bool push_(const char *topic, const char *payload) {
    QueuedOperation operation{};
    operation.type = MQTT_QUEUE_TYPE_PUBLISH;
    operation.qos = 2;
    operation.retain = 1;
    if (this->queue_.full() || !operation.set_data(topic, payload, strlen(payload)))
      return false;
    this->queue_.push(operation);
    return true;
  }
  // Takes the oldest operation as "topic=payload", or "" when the queue is empty.
  std::string take_() {
    QueuedOperation operation;
    if (!this->queue_.pop(operation))
      return "";
    EXPECT_EQ(operation.type, MQTT_QUEUE_TYPE_PUBLISH);
    EXPECT_EQ(operation.qos, 2);
    EXPECT_EQ(operation.retain, 1);
    std::string text = std::string(operation.topic()) + "=" + std::string(operation.payload(), operation.payload_len);
    operation.release();
    return text;
  }

  alignas(QueuedOperation) uint32_t buffer_[OperationQueue<SLOTS>::BUFFER_WORDS]{};
  OperationQueue<SLOTS> queue_;
};

TEST_F(OperationQueueTest, KeepsOrderAcrossTheWrap) {
  for (int round = 0; round < 5; round++) {
    EXPECT_TRUE(this->push_("a", "1"));
    EXPECT_TRUE(this->push_("b", "22"));
    EXPECT_EQ(this->take_(), "a=1");
    EXPECT_EQ(this->take_(), "b=22");
    EXPECT_EQ(this->take_(), "");
  }
}

TEST_F(OperationQueueTest, RefusesWhenFull) {
  EXPECT_TRUE(this->push_("a", "1"));
  EXPECT_TRUE(this->push_("b", "2"));
  EXPECT_TRUE(this->push_("c", "3"));
  EXPECT_FALSE(this->push_("d", "4"));
  EXPECT_EQ(this->take_(), "a=1");
  EXPECT_TRUE(this->push_("d", "4"));
  EXPECT_EQ(this->take_(), "b=2");
  EXPECT_EQ(this->take_(), "c=3");
  EXPECT_EQ(this->take_(), "d=4");
}

TEST_F(OperationQueueTest, EmptyAndOversizedPayloads) {
  QueuedOperation operation{};
  EXPECT_FALSE(operation.set_data("t", "x", 65536));
  ASSERT_TRUE(operation.set_data("topic", nullptr, 3));
  EXPECT_STREQ(operation.topic(), "topic");
  EXPECT_EQ(operation.payload(), nullptr);
  EXPECT_EQ(operation.payload_len, 0);
  operation.release();
}

TEST_F(OperationQueueTest, KeepsBinaryAndLargestPayloads) {
  for (const std::string &payload : {std::string("a\0b\0", 4), std::string(65535, 'x')}) {
    QueuedOperation operation{};
    ASSERT_TRUE(operation.set_data("topic", payload.data(), payload.size()));
    EXPECT_STREQ(operation.topic(), "topic");
    EXPECT_EQ(std::string(operation.payload(), operation.payload_len), payload);
    operation.release();
  }
}

}  // namespace esphome::mqtt::testing
