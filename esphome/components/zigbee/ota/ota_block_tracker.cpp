#include "ota_block_tracker.h"

#include <algorithm>

namespace esphome::zigbee {

// This relies on the stack counting an answer and sending the next request (or
// ending the download once FileOffset >= file size) before the RECEIVING
// callback. Seen on esp-zigbee-lib 2.0.4 and 2.0.5; check again after a
// library update.

void OTABlockTracker::start(uint32_t file_size, uint32_t max_len) {
  *this = OTABlockTracker();
  this->sent_.fill(ANSWERED);
  this->file_size_ = file_size;
  this->max_len_ = max_len;
}

uint32_t OTABlockTracker::find_open_(uint32_t offset, bool newest) const {
  uint32_t found = NO_REQUEST;
  for (uint32_t n = this->sent_count_ > TRACKED ? this->sent_count_ - TRACKED : 0; n < this->sent_count_; n++) {
    if (this->sent_[n % TRACKED] == offset) {
      found = n;
      if (!newest)
        break;
    }
  }
  return found;
}

OTABlockTracker::Step OTABlockTracker::on_block(uint32_t offset, uint32_t len, uint32_t file_offset) {
  Step step;
  const bool running = this->file_size_ > 0 && file_offset < this->file_size_;

  // The request this answers: the oldest open one for its offset.
  const uint32_t request = this->find_open_(offset, false);
  if (request != NO_REQUEST)
    this->sent_[request % TRACKED] = ANSWERED;
  // The request the stack sent before this callback, unless it ended the download instead.
  if (running)
    this->sent_[this->sent_count_++ % TRACKED] = file_offset;

  this->block_len_ = std::max(this->block_len_, len);

  uint32_t pending = NO_REQUEST;
  if (offset <= this->written_ && this->written_ - offset < len) {
    step.skip = this->written_ - offset;
    step.take = len - step.skip;
    this->written_ += step.take;
    this->misses_ = 0;
  } else {
    step.gap = offset > this->written_;
    // An answer to a request older than the newest open one for the missing
    // block: that block's answer is still to come.
    pending = this->find_open_(this->written_, true);
    step.expected =
        this->written_ >= this->file_size_ || (pending != NO_REQUEST && request != NO_REQUEST && pending > request);
    if (!step.expected && ++this->misses_ > MAX_MISSES) {
      step.give_up = true;
      return step;
    }
  }

  if (!running)
    return step;
  const uint32_t one_block_back = this->written_ > this->block_len_ ? this->written_ - this->block_len_ : 0;
  // No answer is longer than this.
  const uint32_t longest = std::max(this->max_len_, this->block_len_);
  uint32_t target;
  if (this->written_ >= this->file_size_) {
    // Complete: the answer to the request just sent ends the download, whatever it holds.
    target = this->file_size_ - 1;
  } else if (file_offset + longest >= this->file_size_) {
    // Near the end: the next full answer, a repeat included, makes the stack
    // ask for the end of the data. None can end the download.
    target = one_block_back;
  } else if (step.gap && (pending == NO_REQUEST || (request != NO_REQUEST && pending < request))) {
    // No request for the missing block, or one that was overtaken and so got lost: ask again.
    target = one_block_back;
  } else {
    return step;
  }
  if (target != file_offset) {
    step.set_offset = true;
    step.offset = target;
  }
  return step;
}

}  // namespace esphome::zigbee
