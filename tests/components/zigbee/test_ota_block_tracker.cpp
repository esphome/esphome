#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <deque>
#include <random>

#include "esphome/components/zigbee/ota/ota_block_tracker.h"

namespace esphome::zigbee::testing {

static constexpr uint32_t BLOCK = 50;

// The stack's OTA client as the tracker expects it: it adds every answer's
// length to FileOffset and asks for the next block from there, or ends the
// download once FileOffset reaches the file size, all before the callback.
class StackModel {
 public:
  // drop_overlapping: the server drops a request that comes while another one
  // is not answered yet (Zigbee2MQTT); otherwise it answers every request (ZHA).
  StackModel(uint32_t size, bool drop_overlapping, double repeat_rate, uint32_t seed)
      : size_(size), drop_overlapping_(drop_overlapping), repeat_rate_(repeat_rate), rng_(seed) {
    this->tracker_.start(size, BLOCK);
  }

  // Runs the download. True when it ended with the whole file taken in order.
  bool run() {
    this->request_(0, false);
    for (uint32_t answers = 0; answers < 1000000; answers++) {
      if (this->answers_.empty()) {
        if (++this->retries_ > 3)
          return false;
        this->open_ = 0;
        this->request_(this->file_offset_, true);
        continue;
      }
      this->retries_ = 0;
      const uint32_t offset = this->answers_.front();
      this->answers_.pop_front();
      this->open_--;
      const uint32_t len = std::min(BLOCK, this->size_ - offset);
      this->file_offset_ += len;
      const bool ended = this->file_offset_ >= this->size_;
      if (!ended)
        this->request_(this->file_offset_, false);
      const OTABlockTracker::Step step = this->tracker_.on_block(offset, len, this->file_offset_);
      if (step.give_up)
        return false;
      if (step.take > 0) {
        // Only data that continues the file may be taken.
        if (offset + step.skip != this->taken_)
          return false;
        this->taken_ += step.take;
      }
      if (ended)
        return this->taken_ == this->size_ && this->tracker_.written() == this->size_;
      if (step.set_offset)
        this->file_offset_ = step.offset;
    }
    return false;
  }

 protected:
  void request_(uint32_t offset, bool retry) {
    if (offset >= this->size_ || (this->drop_overlapping_ && this->open_ > 0 && !retry))
      return;
    this->answers_.push_back(offset);
    this->open_++;
    // A late answer: the stack asked again in the meantime and both answers come.
    if (this->chance_(this->rng_) < this->repeat_rate_) {
      this->answers_.push_back(offset);
      this->open_++;
    }
  }

  OTABlockTracker tracker_;
  std::deque<uint32_t> answers_;
  uint32_t size_;
  uint32_t file_offset_{0};
  uint32_t taken_{0};
  uint32_t open_{0};
  uint32_t retries_{0};
  bool drop_overlapping_;
  double repeat_rate_;
  std::mt19937 rng_;
  std::uniform_real_distribution<double> chance_{0.0, 1.0};
};

TEST(OTABlockTracker, TakesBlocksInOrder) {
  OTABlockTracker tracker;
  tracker.start(120, BLOCK);
  OTABlockTracker::Step step = tracker.on_block(0, 50, 50);
  EXPECT_EQ(step.take, 50u);
  EXPECT_EQ(step.skip, 0u);
  EXPECT_FALSE(step.set_offset);
  EXPECT_EQ(tracker.written(), 50u);
}

TEST(OTABlockTracker, SkipsRepeatedBlock) {
  OTABlockTracker tracker;
  tracker.start(100000, BLOCK);
  tracker.on_block(0, 50, 50);
  OTABlockTracker::Step step = tracker.on_block(0, 50, 100);
  EXPECT_EQ(step.take, 0u);
  EXPECT_FALSE(step.gap);
  EXPECT_EQ(tracker.written(), 50u);
}

TEST(OTABlockTracker, KeepsNewPartOfOverlappingBlock) {
  OTABlockTracker tracker;
  tracker.start(100000, BLOCK);
  tracker.on_block(0, 50, 50);
  OTABlockTracker::Step step = tracker.on_block(20, 50, 100);
  EXPECT_EQ(step.skip, 30u);
  EXPECT_EQ(step.take, 20u);
  EXPECT_EQ(tracker.written(), 70u);
}

TEST(OTABlockTracker, GapAsksForMissingBlockAgain) {
  OTABlockTracker tracker;
  tracker.start(100000, BLOCK);
  tracker.on_block(0, 50, 50);
  // A repeat: the stack now has requests for 50 and for 100 open.
  tracker.on_block(0, 50, 100);
  EXPECT_EQ(tracker.on_block(50, 50, 150).take, 50u);
  // The server dropped the request for 100 and answers the one for 150.
  OTABlockTracker::Step step = tracker.on_block(150, 50, 200);
  EXPECT_EQ(step.take, 0u);
  EXPECT_TRUE(step.gap);
  ASSERT_TRUE(step.set_offset);
  // One block behind the data: the next answer makes the stack ask for 100.
  EXPECT_EQ(step.offset, 50u);
  EXPECT_EQ(tracker.written(), 100u);
}

TEST(OTABlockTracker, RepeatNearTheEndCannotEndTheDownload) {
  OTABlockTracker tracker;
  tracker.start(150, BLOCK);
  tracker.on_block(0, 50, 50);
  // FileOffset is within one block of the end with 50 bytes still missing.
  OTABlockTracker::Step step = tracker.on_block(50, 50, 100);
  EXPECT_EQ(step.take, 50u);
  ASSERT_TRUE(step.set_offset);
  EXPECT_EQ(step.offset, 50u);
}

TEST(OTABlockTracker, GivesUpAfterTooManyBlocksOutOfPlace) {
  OTABlockTracker tracker;
  tracker.start(100000, BLOCK);
  tracker.on_block(0, 50, 50);
  bool gave_up = false;
  // FileOffset cannot be read: nothing can be asked for again.
  for (uint32_t i = 0; i <= OTABlockTracker::MAX_MISSES && !gave_up; i++)
    gave_up = tracker.on_block(500, 50, UINT32_MAX).give_up;
  EXPECT_TRUE(gave_up);
}

TEST(OTABlockTracker, DownloadCompletesWithRepeats) {
  for (bool drop_overlapping : {false, true}) {
    for (double repeat_rate : {0.0, 0.01, 0.05, 0.2}) {
      for (uint32_t size : {50u, 51u, 99u, 100u, 1234u, 36150u}) {
        for (uint32_t seed = 1; seed <= 50; seed++) {
          StackModel stack(size, drop_overlapping, repeat_rate, seed);
          EXPECT_TRUE(stack.run()) << "size " << size << ", repeat rate " << repeat_rate << ", seed " << seed
                                   << (drop_overlapping ? ", server drops overlapping requests" : "");
        }
      }
    }
  }
}

}  // namespace esphome::zigbee::testing
