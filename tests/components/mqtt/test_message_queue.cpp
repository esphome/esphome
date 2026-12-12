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

// Reserves a slot and queues the message, as the client does
static bool enqueue(MQTTMessageQueue &queue, MQTTPendingMessage *message) {
  EXPECT_TRUE(queue.reserve());
  return queue.push(message);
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

// The largest allowed payload must keep its length in the 16-bit field
TEST(MQTTPendingMessage, HoldsAPayloadAtTheLimit) {
  MQTTPendingMessage *message = MQTTPendingMessage::create(StringRef("t"), UINT16_MAX);
  if (message == nullptr)
    GTEST_FAIL() << "allocation failed";  // a plain check, so clang-analyzer sees no leak
  EXPECT_EQ(message->payload_len, UINT16_MAX);
  memset(message->payload(), 'x', UINT16_MAX);
  EXPECT_EQ(strlen(message->payload()), UINT16_MAX);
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
  EXPECT_TRUE(enqueue(queue, make("a", "1")));  // the caller wakes loop()
  EXPECT_FALSE(enqueue(queue, make("b", "2")));
  drain(queue);
  EXPECT_TRUE(enqueue(queue, make("c", "3")));
  drain(queue);
}

TEST(MQTTMessageQueue, TakesMessagesOldestFirst) {
  MQTTMessageQueue queue;
  enqueue(queue, make("a", "1"));
  EXPECT_TRUE(queue.has_work());
  enqueue(queue, make("b", "2"));
  enqueue(queue, make("c", "3"));
  EXPECT_EQ(drain(queue), (std::vector<std::string>{"a", "b", "c"}));
  EXPECT_FALSE(queue.has_work());
}

// take() must reset the tail, or the next push would link onto a freed message
TEST(MQTTMessageQueue, PushAfterTakeStartsANewList) {
  MQTTMessageQueue queue;
  enqueue(queue, make("a", "1"));
  enqueue(queue, make("b", "2"));
  EXPECT_EQ(drain(queue), (std::vector<std::string>{"a", "b"}));
  enqueue(queue, make("c", "3"));
  EXPECT_EQ(drain(queue), (std::vector<std::string>{"c"}));
  EXPECT_FALSE(queue.has_work());
}

// The cap counts every reserved slot, including a taken batch still being dispatched, until it is released
TEST(MQTTMessageQueue, ReserveStopsAtTheCapUntilReleased) {
  MQTTMessageQueue queue;
  for (uint8_t i = 0; i < MQTTMessageQueue::MAX_MESSAGES; i++)
    enqueue(queue, make("t", "x"));
  EXPECT_FALSE(queue.reserve());  // the client drops the next message
  EXPECT_EQ(queue.size(), MQTTMessageQueue::MAX_MESSAGES);
  MQTTPendingMessage *batch = queue.take();
  EXPECT_FALSE(queue.reserve());  // still alive while dispatched
  while (batch != nullptr) {
    MQTTPendingMessage *next = batch->next;
    MQTTPendingMessage::destroy(batch);
    queue.release(1);
    batch = next;
  }
  EXPECT_EQ(queue.size(), 0);
  EXPECT_TRUE(queue.reserve());
  queue.release(1);  // an abandoned reservation gives its slot back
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
