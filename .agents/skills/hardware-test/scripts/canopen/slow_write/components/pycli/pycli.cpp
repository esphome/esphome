#include "pycli.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::pycli {

static const char *const TAG = "pycli";
// the object that stalls; a block download to it must see a slow ack
static constexpr uint16_t SLOW_INDEX = 0x2000;

// plan 0: the full run; 1: quick smoke; 2: fault + fast + segmented only
static const Step PLAN0[] = {
    {"slow-bdl", BDL, SLOW_INDEX, 20000, F_NONE, 10},
    {"slow-bdl-withhold", BDL, SLOW_INDEX, 20000, F_WITHHOLD_AFTER_STALL, 3},
    {"fast-bdl", BDL, 0x2001, 20000, F_NONE, 3},
    {"slow-sdl", SDL, SLOW_INDEX, 3000, F_NONE, 1},
    {"fast-sdl", SDL, 0x2001, 3000, F_NONE, 1},
};
static const Step PLAN1[] = {
    {"slow-bdl", BDL, SLOW_INDEX, 20000, F_NONE, 1},
    {"fast-bdl", BDL, 0x2001, 2000, F_NONE, 1},
};
static const Step PLAN2[] = {
    {"slow-bdl-withhold", BDL, SLOW_INDEX, 20000, F_WITHHOLD_AFTER_STALL, 3},
    {"fast-bdl", BDL, 0x2001, 20000, F_NONE, 3},
    {"slow-sdl", SDL, SLOW_INDEX, 3000, F_NONE, 1},
    {"fast-sdl", SDL, 0x2001, 3000, F_NONE, 1},
};

static const struct {
  const Step *steps;
  size_t n;
} PLANS[] = {{PLAN0, std::size(PLAN0)}, {PLAN1, std::size(PLAN1)}, {PLAN2, std::size(PLAN2)}};

void PyCli::setup() {
  this->steps_ = PLANS[this->plan_].steps;
  this->n_steps_ = PLANS[this->plan_].n;
  this->buf_ = std::make_unique<uint8_t[]>(MAX_SIZE);
  this->bus_->add_frame_callback([this](const canbus::CanFrame &f) { this->on_frame_(f); });
  this->next_at_ = millis() + this->start_delay_;
  ESP_LOGI(TAG, "CLIREADY plan=%d steps=%u server=0x%02x", this->plan_, (unsigned) this->n_steps_, this->server_);
}

void PyCli::loop() {
  const uint32_t now = millis();
  if (this->state_ == IDLE) {
    if (this->finished_ || (int32_t) (now - this->next_at_) < 0)
      return;
    this->start_();
    return;
  }
  // python-canopen reads one response at a time, in order, each with a 2 s timeout
  while (this->state_ != IDLE && this->q_n_ > 0) {
    Resp r = this->q_[this->q_head_];
    this->q_head_ = (this->q_head_ + 1) % Q_LEN;
    this->q_n_--;
    this->handle_(r);
  }
  // handle_() and send_block_() move wait_since_ past now: read the clock again
  if (this->state_ != IDLE && millis() - this->wait_since_ > RESPONSE_TIMEOUT_MS) {
    this->client_abort_(0x05040000, "timeout");
  }
}

void PyCli::on_frame_(const canbus::CanFrame &f) {
  if (f.use_extended_id)
    return;
  const uint32_t now = millis();
  if (f.can_id == 0x700u + this->server_) {
    this->hb_++;
    if (this->hb_last_ != 0) {
      uint32_t gap = now - this->hb_last_;
      this->hb_max_gap_ = std::max(this->hb_max_gap_, gap);
      if (gap > 150)
        this->hb_long_++;
      if (gap < 50)
        this->hb_short_++;
    }
    this->hb_last_ = now;
    return;
  }
  if (f.can_id != 0x580u + this->server_ || f.can_data_length_code < 8 || this->state_ == IDLE)
    return;
  if (this->q_n_ == Q_LEN) {
    this->q_overflow_++;
    return;
  }
  Resp &r = this->q_[(this->q_head_ + this->q_n_) % Q_LEN];
  memcpy(r.d, f.data, 8);
  r.t = now;
  this->q_n_++;
}

void PyCli::start_() {
  if (this->step_i_ >= this->n_steps_) {
    ESP_LOGI(TAG, "DONE pass=%u fail=%u", (unsigned) this->pass_, (unsigned) this->fail_);
    this->finished_ = true;
    return;
  }
  this->st_ = &this->steps_[this->step_i_];
  const Step *s = this->st_;
  this->dl_no_++;
  // the data: xorshift32 seeded per download, like the author's random bytes
  uint32_t x = this->dl_no_ * 0x9E3779B9u + 1u;
  for (uint32_t i = 0; i < s->size; i++) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    this->buf_[i] = static_cast<uint8_t>(x);
  }
  this->crc16_ = crc16be(this->buf_.get(), s->size);
  this->crc32_ = crc32(0, this->buf_.get(), s->size);
  this->pos_ = this->block_start_ = 0;
  this->blocks_ = this->early_ = this->early_after_stall_ = this->resent_ = this->stall_acks_ = 0;
  this->withheld_ = this->rec_bad_ = this->rec_n_ = 0;
  this->withhold_next_ = false;
  this->withheld_block_ = -1;
  this->last_ack_slow_ = false;
  this->send_fail_ = this->q_overflow_ = 0;
  this->end_sent_ = false;
  this->hb_ = this->hb_max_gap_ = this->hb_long_ = this->hb_short_ = 0;
  this->hb_last_ = 0;
  this->rec_[0] = 0;
  this->t0_ = millis();
  this->clear_queue_();
  this->wait_since_ = this->t0_;
  // initiate, size indicated (block download: CRC supported)
  this->state_ = s->kind == BDL ? BDL_INIT : SDL_INIT;
  this->send_idx_(s->kind == BDL ? 0xC6 : 0x21, s->size);
}

void PyCli::send_block_() {
  const Step *s = this->st_;
  this->block_start_ = this->pos_;
  this->sent_ = 0;
  bool withhold = this->withhold_next_;
  this->withhold_next_ = false;
  for (uint8_t seq = 1; seq <= this->blksize_ && this->pos_ < s->size; seq++) {
    uint32_t n = std::min<uint32_t>(7, s->size - this->pos_);
    bool end = this->pos_ + n >= s->size;
    uint8_t d[8] = {0};
    d[0] = seq | (end ? 0x80 : 0);
    memcpy(d + 1, this->buf_.get() + this->pos_, n);
    this->pos_ += n;
    this->sent_ = seq;
    if (end) {
      this->end_sent_ = true;
      this->last_len_ = n;
    }
    if (withhold && seq == this->blksize_ && !end) {
      this->withheld_++;
      this->withheld_block_ = this->blocks_;
      continue;  // dropped on purpose: the server must time the sub-block out and ack seq-1
    }
    this->send_(d);
  }
  this->block_sent_at_ = millis();
  this->wait_since_ = this->block_sent_at_;
  this->state_ = BDL_ACK;
}

void PyCli::handle_(const Resp &r) {
  const uint8_t *d = r.d;
  const Step *s = this->st_;
  this->wait_since_ = millis();
  if (d[0] == 0x80) {
    this->finish_(false, encode_value_le<uint32_t>(d + 4), "server-abort");
    return;
  }
  switch (this->state_) {
    case BDL_INIT:
      if ((d[0] & 0xE0) != 0xA0) {
        this->client_abort_(0x05040001, "init-resp");
        return;
      }
      this->blksize_ = d[4];
      this->send_block_();
      return;
    case BDL_ACK: {
      if ((d[0] & 0xE0) != 0xA0 || (d[0] & 0x03) != 0x02) {
        this->client_abort_(0x05040001, "ack-resp");
        return;
      }
      uint8_t ackseq = d[1], nb = d[2];
      int32_t wait = (int32_t) (r.t - this->block_sent_at_);
      bool slow = wait >= (int32_t) STALL_ACK_MS;
      bool withheld_block = this->withheld_block_ == (int32_t) this->blocks_;
      bool short_ack = ackseq != this->sent_;
      // the recovery ack itself takes the sub-block timeout (~700 ms): not a stall
      bool stall = slow && !withheld_block;
      const char *tag;
      if (withheld_block) {
        // the server must time the sub-block out (~700 ms) and ack the segment before the missing one
        bool good = ackseq + 1 == this->sent_ && slow;
        if (!good)
          this->rec_bad_++;
        tag = good ? " RECOVERY" : " RECOVERY-BAD";
        if (this->rec_n_ + 8 < sizeof(this->rec_)) {
          this->rec_n_ +=
              snprintf(this->rec_ + this->rec_n_, sizeof(this->rec_) - this->rec_n_, "%d/%u,", (int) wait, ackseq);
        }
        this->withheld_block_ = -1;
      } else {
        if (short_ack) {
          this->early_++;
          if (this->last_ack_slow_)
            this->early_after_stall_++;
        }
        if (stall)
          this->stall_acks_++;
        tag = stall ? (short_ack ? " SLOW-EARLY" : " SLOW") : (short_ack ? " EARLY" : "");
      }
      ESP_LOGI(TAG, "ACK dl=%u b=%u t=%u sent=%u ack=%u nb=%u wait=%d%s", (unsigned) this->dl_no_,
               (unsigned) this->blocks_, (unsigned) (r.t - this->t0_), this->sent_, ackseq, nb, (int) wait, tag);
      this->blocks_++;
      this->last_ack_slow_ = stall;
      if (short_ack) {
        // python-canopen _retransmit: resend the segments after ackseq as a new sub-block
        this->resent_ += this->sent_ - ackseq;
        this->pos_ = this->block_start_ + ackseq * 7u;
        this->end_sent_ = false;
      }
      this->blksize_ = nb;
      if (stall && s->fault == F_WITHHOLD_AFTER_STALL)
        this->withhold_next_ = true;
      if (this->end_sent_ && !short_ack) {
        // close(): request_response clears the queue first
        this->clear_queue_();
        this->state_ = BDL_END;
        uint8_t end[8] = {static_cast<uint8_t>(0xC1 | ((7 - this->last_len_) << 2))};
        put_le16(end + 1, this->crc16_);
        this->send_(end);
        return;
      }
      this->send_block_();
      return;
    }
    case BDL_END:
      if ((d[0] & 0xE3) != 0xA1) {
        this->client_abort_(0x05040001, "end-resp");
        return;
      }
      this->finish_(true, 0, "ok");
      return;
    case SDL_INIT:
      if (d[0] != 0x60) {
        this->client_abort_(0x05040001, "sdl-init-resp");
        return;
      }
      this->toggle_ = 0;
      this->state_ = SDL_SEG;
      this->send_seg_();
      return;
    case SDL_SEG:
      if (d[0] != (0x20 | (this->toggle_ << 4))) {
        this->client_abort_(0x05040001, "sdl-seg-resp");
        return;
      }
      this->pos_ += this->seg_n_;
      this->toggle_ ^= 1;
      if (this->pos_ >= s->size) {
        this->finish_(true, 0, "ok");
        return;
      }
      this->send_seg_();
      return;
    default:
      return;
  }
}

void PyCli::send_seg_() {
  const Step *s = this->st_;
  uint32_t n = std::min<uint32_t>(7, s->size - this->pos_);
  bool last = this->pos_ + n == s->size;
  uint8_t d[8] = {0};
  d[0] = (this->toggle_ << 4) | ((7 - n) << 1) | (last ? 1 : 0);
  memcpy(d + 1, this->buf_.get() + this->pos_, n);
  this->seg_n_ = n;
  this->clear_queue_();
  this->wait_since_ = millis();
  this->send_(d);
}

void PyCli::send_idx_(uint8_t cmd, uint32_t value) {
  uint8_t d[8] = {cmd};
  put_le16(d + 1, this->st_->index);  // subindex 0
  put_le32(d + 4, value);
  this->send_(d);
}

void PyCli::client_abort_(uint32_t code, const char *why) {
  this->send_idx_(0x80, code);
  this->finish_(false, 0, why);
}

void PyCli::finish_(bool ok, uint32_t abort, const char *why) {
  const Step *s = this->st_;
  const uint32_t ms = millis() - this->t0_;
  bool pass = ok && this->early_ == 0 && this->rec_bad_ == 0 &&
              (s->fault != F_WITHHOLD_AFTER_STALL || this->withheld_ > 0) &&
              (s->kind != BDL || s->index != SLOW_INDEX || this->stall_acks_ > 0);
  if (pass) {
    this->pass_++;
  } else {
    this->fail_++;
  }
  ESP_LOGI(TAG,
           "RES %s %s dl=%u idx=0x%04x why=%s abort=%08x size=%u crc32=%08x ms=%u blocks=%u early=%u "
           "early_after_stall=%u resent=%u stall_acks=%u withheld=%u rec_bad=%u rec=%s hb=%u hb_maxgap=%u hb_gt150=%u "
           "hb_lt50=%u sendfail=%u qovf=%u",
           pass ? LOG_STR_LITERAL("PASS") : LOG_STR_LITERAL("FAIL"), s->name, (unsigned) this->dl_no_, s->index, why,
           (unsigned) abort, (unsigned) s->size, (unsigned) this->crc32_, (unsigned) ms, (unsigned) this->blocks_,
           (unsigned) this->early_, (unsigned) this->early_after_stall_, (unsigned) this->resent_,
           (unsigned) this->stall_acks_, (unsigned) this->withheld_, (unsigned) this->rec_bad_,
           this->rec_n_ ? this->rec_ : LOG_STR_LITERAL("-"), (unsigned) this->hb_, (unsigned) this->hb_max_gap_,
           (unsigned) this->hb_long_, (unsigned) this->hb_short_, (unsigned) this->send_fail_,
           (unsigned) this->q_overflow_);
  this->state_ = IDLE;
  // the server's 1 s SDO timeout ends a half-finished transfer before the next initiate
  this->next_at_ = millis() + (ok ? 500 : 1500);
  if (++this->rep_ >= s->count) {
    this->rep_ = 0;
    this->step_i_++;
  }
}

}  // namespace esphome::pycli
