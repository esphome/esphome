#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

#include "esphome/components/mqtt/mqtt_message_queue.h"

namespace esphome::mqtt::testing {

static MQTTPendingMessage *make(const char *topic, const char *payload) {
  const size_t len = strlen(payload);
  MQTTPendingMessage *message = MQTTPendingMessage::create(StringRef(topic), len);
  memcpy(message->payload(), payload, len);
  return message;
}

// Takes the list and returns its topics in order, freeing each message and releasing them, as the client does
static std::vector<std::string> drain(MQTTMessageQueue &queue) {
  std::vector<std::string> topics;
  uint8_t freed = 0;
  for (MQTTPendingMessage *message = queue.take(); message != nullptr; freed++) {
    MQTTPendingMessage *next = message->next;
    topics.emplace_back(message->topic(), message->topic_len);
    MQTTPendingMessage::destroy(message);
    message = next;
  }
  queue.release(freed);
  return topics;
}

struct LayoutCase {
  const char *topic;
  const char *payload;
};

class MQTTPendingMessageLayout : public ::testing::TestWithParam<LayoutCase> {};

TEST_P(MQTTPendingMessageLayout, HoldsTopicAndPayloadEachEndingInNul) {
  const LayoutCase &c = GetParam();
  MQTTPendingMessage *message = make(c.topic, c.payload);
  EXPECT_EQ(message->topic_len, strlen(c.topic));
  EXPECT_EQ(message->payload_len, strlen(c.payload));
  EXPECT_STREQ(message->topic(), c.topic);
  EXPECT_STREQ(message->payload(), c.payload);
  MQTTPendingMessage::destroy(message);
}

INSTANTIATE_TEST_SUITE_P(Messages, MQTTPendingMessageLayout,
                         ::testing::Values(LayoutCase{"home/switch/set", "ON"}, LayoutCase{"esphome/discover", ""}));

// Chunks arrive at increasing offsets into the payload, as the receive callback writes them
TEST(MQTTPendingMessage, ChunksFillThePayloadInPlace) {
  MQTTPendingMessage *message = MQTTPendingMessage::create(StringRef("t"), 6);
  memcpy(message->payload() + 0, "abc", 3);
  memcpy(message->payload() + 3, "def", 3);
  EXPECT_STREQ(message->payload(), "abcdef");
  EXPECT_STREQ(message->topic(), "t");
  MQTTPendingMessage::destroy(message);
}

TEST(MQTTMessageQueue, StartsEmpty) {
  MQTTMessageQueue queue;
  EXPECT_FALSE(queue.has_work());
  EXPECT_EQ(queue.size(), 0);
  EXPECT_EQ(queue.take(), nullptr);
}

TEST(MQTTMessageQueue, PushReportsAnEmptyListOncePerBatch) {
  MQTTMessageQueue queue;
  EXPECT_TRUE(queue.push(make("a", "1")));  // the caller wakes loop()
  EXPECT_FALSE(queue.push(make("b", "2")));
  drain(queue);
  EXPECT_TRUE(queue.push(make("c", "3")));
  drain(queue);
}

TEST(MQTTMessageQueue, TakesMessagesOldestFirst) {
  MQTTMessageQueue queue;
  queue.push(make("a", "1"));
  EXPECT_TRUE(queue.has_work());
  queue.push(make("b", "2"));
  queue.push(make("c", "3"));
  EXPECT_EQ(drain(queue), (std::vector<std::string>{"a", "b", "c"}));
  EXPECT_FALSE(queue.has_work());
}

// take() must reset the tail, or the next push would link onto a freed message
TEST(MQTTMessageQueue, PushAfterTakeStartsANewList) {
  MQTTMessageQueue queue;
  queue.push(make("a", "1"));
  queue.push(make("b", "2"));
  EXPECT_EQ(drain(queue), (std::vector<std::string>{"a", "b"}));
  queue.push(make("c", "3"));
  EXPECT_EQ(drain(queue), (std::vector<std::string>{"c"}));
  EXPECT_FALSE(queue.has_work());
}

// The cap counts a taken batch until it is released, so dispatching one cannot let another MAX_MESSAGES in
TEST(MQTTMessageQueue, FullCountsTheBatchBeingDispatched) {
  MQTTMessageQueue queue;
  for (uint8_t i = 0; i < MQTTMessageQueue::MAX_MESSAGES; i++) {
    EXPECT_FALSE(queue.full());
    queue.push(make("t", "x"));
  }
  EXPECT_TRUE(queue.full());  // the client drops the next message
  MQTTPendingMessage *batch = queue.take();
  EXPECT_TRUE(queue.full());  // still alive while dispatched
  uint8_t freed = 0;
  while (batch != nullptr) {
    MQTTPendingMessage *next = batch->next;
    MQTTPendingMessage::destroy(batch);
    batch = next;
    freed++;
  }
  queue.release(freed);
  EXPECT_FALSE(queue.full());
  EXPECT_EQ(queue.size(), 0);
}

TEST(MQTTMessageQueue, CountsDropsUntilReported) {
  MQTTMessageQueue queue;
  queue.count_drop();
  queue.count_drop();
  EXPECT_TRUE(queue.has_work());  // loop() reports drops even with nothing waiting
  EXPECT_EQ(queue.take_drops(), 2);
  EXPECT_EQ(queue.take_drops(), 0);
  EXPECT_FALSE(queue.has_work());
}

}  // namespace esphome::mqtt::testing
