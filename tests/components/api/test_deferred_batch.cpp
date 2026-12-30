#include <gtest/gtest.h>

#include "esphome/components/api/api_deferred_batch.h"

namespace esphome::api::testing {

class DeferredBatchTest : public ::testing::Test {
 protected:
  static constexpr uint16_t STATE = 1;
  static constexpr uint16_t PING = 2;
  EntityBase entities_[3];
  DeferredBatch batch_;
  // As APIConnection::schedule_message_ queues an item
  bool add_(EntityBase *entity, uint16_t message_type) {
    return this->batch_.is_queued(entity, message_type) || this->batch_.try_append(entity, message_type, 8, 0) ||
           this->batch_.grow_and_append(entity, message_type, 8, 0);
  }
};

TEST_F(DeferredBatchTest, FrontItemKeepsTheQueuedOrder) {
  for (auto &entity : this->entities_)
    this->add_(&entity, STATE);

  this->batch_.add_item_front(nullptr, PING, 4);

  // A swap would have moved the oldest item to the back
  std::vector<EntityBase *> order;
  order.reserve(this->batch_.size());
  for (const auto &item : this->batch_)
    order.push_back(item.entity);
  EXPECT_EQ(order, (std::vector<EntityBase *>{nullptr, &this->entities_[0], &this->entities_[1], &this->entities_[2]}));
  EXPECT_EQ(this->batch_[0].message_type, PING);
}

TEST_F(DeferredBatchTest, FrontItemIntoAnEmptyBatch) {
  this->batch_.add_item_front(nullptr, PING, 4);
  ASSERT_EQ(this->batch_.size(), 1u);
  EXPECT_EQ(this->batch_[0].message_type, PING);
}

TEST_F(DeferredBatchTest, StatesAreQueuedOnce) {
  this->add_(&this->entities_[0], STATE);
  this->add_(&this->entities_[0], STATE);
  EXPECT_EQ(this->batch_.size(), 1u);
}

TEST_F(DeferredBatchTest, ContainsMatchesEntityAndMessageType) {
  this->add_(&this->entities_[0], STATE);
  EXPECT_TRUE(this->batch_.contains(&this->entities_[0], STATE));
  EXPECT_FALSE(this->batch_.contains(&this->entities_[0], PING));
  EXPECT_FALSE(this->batch_.contains(&this->entities_[1], STATE));
}

TEST_F(DeferredBatchTest, GrowsAndKeepsOrderAcrossRemoveFront) {
  EntityBase entities[40];
  for (auto &entity : entities)
    EXPECT_TRUE(this->add_(&entity, STATE));
  ASSERT_EQ(this->batch_.size(), 40u);
  this->batch_.remove_front(15);
  ASSERT_EQ(this->batch_.size(), 25u);
  const EntityBase *expected = &entities[15];
  for (const auto &item : this->batch_)
    EXPECT_EQ(item.entity, expected++);
  this->batch_.clear();
  this->batch_.release_buffer();
  EXPECT_TRUE(this->batch_.empty());
  EXPECT_TRUE(this->add_(&entities[0], STATE));
  EXPECT_EQ(this->batch_[0].entity, &entities[0]);
}

}  // namespace esphome::api::testing
