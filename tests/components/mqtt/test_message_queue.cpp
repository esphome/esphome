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

// Takes the list and returns its topics in order, freeing each message
static std::vector<std::string> drain(MQTTMessageQueue &queue) {
  std::vector<std::string> topics;
  for (MQTTPendingMessage *message = queue.take(); message != nullptr;) {
    MQTTPendingMessage *next = message->next;
    topics.emplace_back(message->topic(), message->topic_len);
    MQTTPendingMessage::destroy(message);
    message = next;
  }
  return topics;
}

TEST(MQTTPendingMessage, HoldsTopicAndPayloadEachEndingInNul) {
  MQTTPendingMessage *message = make("home/switch/set", "ON");
  EXPECT_EQ(message->topic_len, 15);
  EXPECT_EQ(message->payload_len, 2);
  EXPECT_STREQ(message->topic(), "home/switch/set");
  EXPECT_STREQ(message->payload(), "ON");
  MQTTPendingMessage::destroy(message);
}

TEST(MQTTPendingMessage, EmptyPayloadIsAnEmptyString) {
  MQTTPendingMessage *message = make("esphome/discover", "");
  EXPECT_EQ(message->payload_len, 0);
  EXPECT_STREQ(message->payload(), "");
  EXPECT_STREQ(message->topic(), "esphome/discover");
  MQTTPendingMessage::destroy(message);
}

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
  EXPECT_TRUE(queue.empty());
  EXPECT_EQ(queue.take(), nullptr);
}

TEST(MQTTMessageQueue, TakesMessagesOldestFirst) {
  MQTTMessageQueue queue;
  queue.push(make("a", "1"));
  EXPECT_FALSE(queue.empty());
  queue.push(make("b", "2"));
  queue.push(make("c", "3"));
  EXPECT_EQ(drain(queue), (std::vector<std::string>{"a", "b", "c"}));
  EXPECT_TRUE(queue.empty());
}

// take() must reset the tail, or the next push would link onto a freed message
TEST(MQTTMessageQueue, PushAfterTakeStartsANewList) {
  MQTTMessageQueue queue;
  queue.push(make("a", "1"));
  queue.push(make("b", "2"));
  EXPECT_EQ(drain(queue), (std::vector<std::string>{"a", "b"}));
  queue.push(make("c", "3"));
  EXPECT_FALSE(queue.empty());
  EXPECT_EQ(drain(queue), (std::vector<std::string>{"c"}));
  EXPECT_TRUE(queue.empty());
}

}  // namespace esphome::mqtt::testing
