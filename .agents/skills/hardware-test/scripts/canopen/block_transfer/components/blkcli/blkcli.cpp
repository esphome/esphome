#include "blkcli.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::blkcli {

static const char *const TAG = "blkcli";
static constexpr uint16_t DL_INDEX = 0x3000;
static constexpr uint16_t UL_INDEX = 0x3100;
static constexpr uint16_t SIZE_INDEX = 0x3001;
static constexpr uint32_t RX_TIMEOUT_MS = 3000;
static constexpr uint32_t UL_SILENCE_MS = 60;

// clang-format off
static const Step PLAN_MAIN[] = {
    {"bdl1000", BDL, 1000, 0, true, F_NONE, 0, 0, 0},
    {"bdl1024", BDL, 1024, 0, true, F_NONE, 0, 0, 0},
    {"bdl4096", BDL, 4096, 0, true, F_NONE, 0, 0, 0},
    {"bdl4099", BDL, 4099, 0, true, F_NONE, 0, 0, 0},
    {"bdl65536", BDL, 65536, 0, true, F_NONE, 0, 0, 0},
    {"bul1000", BUL, 1000, 127, true, F_NONE, 0, 0, 0},
    {"bul4096", BUL, 4096, 127, true, F_NONE, 0, 0, 0},
    {"bul4099", BUL, 4099, 127, true, F_NONE, 0, 0, 0},
    {"bul65536", BUL, 65536, 127, true, F_NONE, 0, 0, 0},
    {"bul4096b16nc", BUL, 4096, 16, false, F_NONE, 0, 0, 0},
    {"bul4096b32", BUL, 4096, 32, true, F_NONE, 0, 0, 0},
    {"sdl4096", SDL, 4096, 0, false, F_NONE, 0, 0, 0},
    {"sul4096", SUL, 4096, 0, false, F_NONE, 0, 0, 0},
    {"f-drop", BDL, 4096, 0, true, F_DROP, 1, 6, 0},
    {"f-withhold", BDL, 4096, 0, true, F_WITHHOLD, 2, 0, 0},
    {"f-badcrc", BDL, 1000, 0, true, F_BADCRC, 0, 0, 0x05040004},
    {"f-cabort", BDL, 4096, 0, true, F_ABORT, 1, 0, 0},
    {"after-cabort", BDL, 4096, 0, true, F_NONE, 0, 0, 0},
    {"f-noend", BDL, 1000, 0, true, F_NOEND, 0, 0, 0x05040000},
    {"after-noend", BDL, 1000, 0, true, F_NONE, 0, 0, 0},
    {"f-pause300", BDL, 4096, 0, true, F_PAUSE, 1, 10, 0, 300},
    {"f-pause1200", BDL, 4096, 0, true, F_PAUSE, 1, 10, 0, 1200},
    {"after-pause", BDL, 4096, 0, true, F_NONE, 0, 0, 0},
    {"f-ulpause500", BUL, 4096, 32, true, F_PAUSE, 1, 0, 0, 500},
    {"f-ulpause1500", BUL, 4096, 32, true, F_PAUSE, 1, 0, 0x05040000, 1500},
    {"after-ulpause", BUL, 4096, 32, true, F_NONE, 0, 0, 0},
    {"f-ulignore", BUL, 4096, 32, true, F_IGNORE, 1, 6, 0},
    {"f-ulabort", BUL, 4096, 32, true, F_ABORT, 1, 0, 0},
    {"after-ulabort", BUL, 4096, 32, true, F_NONE, 0, 0, 0},
    {"sdl100", SDL, 100, 0, false, F_NONE, 0, 0, 0},
    {"sul100", SUL, 100, 0, false, F_NONE, 0, 0, 0},
};
static const Step PLAN_PICO[] = {
    {"bdl1024", BDL, 1024, 0, true, F_NONE, 0, 0, 0},
    {"bdl4096", BDL, 4096, 0, true, F_NONE, 0, 0, 0},
    {"bul4096", BUL, 4096, 127, true, F_NONE, 0, 0, 0},
    {"bul4096b32", BUL, 4096, 32, true, F_NONE, 0, 0, 0},
    {"bul4096b3", BUL, 4096, 3, true, F_NONE, 0, 0, 0},
    {"bul16384", BUL, 16384, 127, true, F_NONE, 0, 0, 0},
    {"sdl4096", SDL, 4096, 0, false, F_NONE, 0, 0, 0},
    {"sul4096", SUL, 4096, 0, false, F_NONE, 0, 0, 0},
    {"f-badcrc", BDL, 1000, 0, true, F_BADCRC, 0, 0, 0x05040004},
    {"after-badcrc", BDL, 1000, 0, true, F_NONE, 0, 0, 0},
};
static const Step PLAN_BASE[] = {
    {"sdl4096", SDL, 4096, 0, false, F_NONE, 0, 0, 0},
    {"sul4096", SUL, 4096, 0, false, F_NONE, 0, 0, 0},
    {"sdl1000", SDL, 1000, 0, false, F_NONE, 0, 0, 0},
    {"sul1000", SUL, 1000, 0, false, F_NONE, 0, 0, 0},
    {"bdl1000-rej", BDL, 1000, 0, true, F_NONE, 0, 0, 0x05040001},
    {"bul1000-rej", BUL, 1000, 127, true, F_NONE, 0, 0, 0x05040001},
    {"sdl100", SDL, 100, 0, false, F_NONE, 0, 0, 0},
    {"sul100", SUL, 100, 0, false, F_NONE, 0, 0, 0},
};
static const Step PLAN_LOOP[] = {
    {"bdl4096", BDL, 4096, 0, true, F_NONE, 0, 0, 0},
    {"bul4096", BUL, 4096, 127, true, F_NONE, 0, 0, 0},
};
static const Step PLAN_QUICK[] = {
    {"bdl1024", BDL, 1024, 0, true, F_NONE, 0, 0, 0},
    {"bdl4096", BDL, 4096, 0, true, F_NONE, 0, 0, 0},
    {"bul4096", BUL, 4096, 127, true, F_NONE, 0, 0, 0},
    {"sdl1024", SDL, 1024, 0, false, F_NONE, 0, 0, 0},
    {"sul1024", SUL, 1024, 0, false, F_NONE, 0, 0, 0},
};
static const Step PLAN_PICOUL[] = {
    {"bul1000b32", BUL, 1000, 32, true, F_NONE, 0, 0, 0},
    {"bul4096", BUL, 4096, 127, true, F_NONE, 0, 0, 0},
    {"bul4096b32", BUL, 4096, 32, true, F_NONE, 0, 0, 0},
    {"bul4096b3", BUL, 4096, 3, true, F_NONE, 0, 0, 0},
    {"bul16384", BUL, 16384, 127, true, F_NONE, 0, 0, 0},
};
static const Step PLAN_PICODL[] = {
    {"bdl1024", BDL, 1024, 0, true, F_NONE, 0, 0, 0},
    {"bdl4096", BDL, 4096, 0, true, F_NONE, 0, 0, 0},
    {"sdl4096", SDL, 4096, 0, false, F_NONE, 0, 0, 0},
};
static const Step PLAN_MAIN32[] = {
    {"bdl1000", BDL, 1000, 0, true, F_NONE, 0, 0, 0},
    {"bdl1024", BDL, 1024, 0, true, F_NONE, 0, 0, 0},
    {"bdl4096", BDL, 4096, 0, true, F_NONE, 0, 0, 0},
    {"bdl4099", BDL, 4099, 0, true, F_NONE, 0, 0, 0},
    {"bdl65536", BDL, 65536, 0, true, F_NONE, 0, 0, 0},
    {"bul1000b32", BUL, 1000, 32, true, F_NONE, 0, 0, 0},
    {"bul4096b32x", BUL, 4096, 32, true, F_NONE, 0, 0, 0},
    {"bul4099b32", BUL, 4099, 32, true, F_NONE, 0, 0, 0},
    {"bul65536b32", BUL, 65536, 32, true, F_NONE, 0, 0, 0},
    {"bul4096b16nc", BUL, 4096, 16, false, F_NONE, 0, 0, 0},
    {"bul4096b32", BUL, 4096, 32, true, F_NONE, 0, 0, 0},
    {"sdl4096", SDL, 4096, 0, false, F_NONE, 0, 0, 0},
    {"sul4096", SUL, 4096, 0, false, F_NONE, 0, 0, 0},
    {"f-drop", BDL, 4096, 0, true, F_DROP, 1, 6, 0},
    {"f-withhold", BDL, 4096, 0, true, F_WITHHOLD, 2, 0, 0},
    {"f-badcrc", BDL, 1000, 0, true, F_BADCRC, 0, 0, 0x05040004},
    {"f-cabort", BDL, 4096, 0, true, F_ABORT, 1, 0, 0},
    {"after-cabort", BDL, 4096, 0, true, F_NONE, 0, 0, 0},
    {"f-noend", BDL, 1000, 0, true, F_NOEND, 0, 0, 0x05040000},
    {"after-noend", BDL, 1000, 0, true, F_NONE, 0, 0, 0},
    {"f-pause300", BDL, 4096, 0, true, F_PAUSE, 1, 10, 0, 300},
    {"f-pause1200", BDL, 4096, 0, true, F_PAUSE, 1, 10, 0, 1200},
    {"after-pause", BDL, 4096, 0, true, F_NONE, 0, 0, 0},
    {"f-ulpause500", BUL, 4096, 32, true, F_PAUSE, 1, 0, 0, 500},
    {"f-ulpause1500", BUL, 4096, 32, true, F_PAUSE, 1, 0, 0x05040000, 1500},
    {"after-ulpause", BUL, 4096, 32, true, F_NONE, 0, 0, 0},
    {"f-ulignore", BUL, 4096, 32, true, F_IGNORE, 1, 6, 0},
    {"f-ulabort", BUL, 4096, 32, true, F_ABORT, 1, 0, 0},
    {"after-ulabort", BUL, 4096, 32, true, F_NONE, 0, 0, 0},
    {"sdl100", SDL, 100, 0, false, F_NONE, 0, 0, 0},
    {"sul100", SUL, 100, 0, false, F_NONE, 0, 0, 0},
    {"bul-b33-rej", BUL, 1000, 33, true, F_NONE, 0, 0, 0x05040002},
    {"bul-b127-rej", BUL, 1000, 127, true, F_NONE, 0, 0, 0x05040002},
    {"after-rej", BUL, 1000, 32, true, F_NONE, 0, 0, 0},
};
static const Step PLAN_PICO2[] = {
    {"bdl1024", BDL, 1024, 0, true, F_NONE, 0, 0, 0},
    {"bdl4096", BDL, 4096, 0, true, F_NONE, 0, 0, 0},
    {"bdl4099", BDL, 4099, 0, true, F_NONE, 0, 0, 0},
    {"bul1000b2", BUL, 1000, 2, true, F_NONE, 0, 0, 0},
    {"bul4096b2", BUL, 4096, 2, true, F_NONE, 0, 0, 0},
    {"bul4099b2", BUL, 4099, 2, true, F_NONE, 0, 0, 0},
    {"bul4096b4", BUL, 4096, 4, true, F_NONE, 0, 0, 0},
    {"bul-b5-rej", BUL, 1000, 5, true, F_NONE, 0, 0, 0x05040002},
    {"bul-b127-rej", BUL, 1000, 127, true, F_NONE, 0, 0, 0x05040002},
    {"bul16384b2", BUL, 16384, 2, true, F_NONE, 0, 0, 0},
    {"sdl4096", SDL, 4096, 0, false, F_NONE, 0, 0, 0},
    {"sul4096", SUL, 4096, 0, false, F_NONE, 0, 0, 0},
    {"f-badcrc", BDL, 1000, 0, true, F_BADCRC, 0, 0, 0x05040004},
    {"after-badcrc", BDL, 1000, 0, true, F_NONE, 0, 0, 0},
};
// clang-format on

// in the order of PLANS in __init__.py
struct Plan {
  const Step *steps;
  size_t n;
};
template<size_t N> static constexpr Plan plan_of(const Step (&steps)[N]) { return {steps, N}; }
static const Plan PLANS[] = {plan_of(PLAN_MAIN),   plan_of(PLAN_PICO),   plan_of(PLAN_BASE),
                             plan_of(PLAN_LOOP),   plan_of(PLAN_QUICK),  plan_of(PLAN_PICOUL),
                             plan_of(PLAN_PICODL), plan_of(PLAN_MAIN32), plan_of(PLAN_PICO2)};

void BlkCli::setup() {
  this->steps_ = PLANS[this->plan_].steps;
  this->n_steps_ = PLANS[this->plan_].n;
  this->bus_->add_frame_callback([this](const canbus::CanFrame &f) { this->on_frame_(f); });
  this->settle_until_ = millis() + this->start_delay_;
  ESP_LOGI(TAG, "CLIREADY plan=%d steps=%u server=0x%02x repeat=%u", this->plan_, (unsigned) this->n_steps_,
           this->server_, (unsigned) this->repeat_);
}

bool BlkCli::send_(const uint8_t *d) {
  this->frames_tx_++;
  if (this->bus_->send_data(0x600 + this->server_, false, false, d, 8) == canbus::ERROR_OK)
    return true;
  this->send_fail_++;
  return false;
}

void BlkCli::loop() {
  const uint32_t now = millis();
  if (this->stim_ && this->started_ && this->round_ < this->repeat_)
    this->stim_tick_();
  if (this->state_ == BDL_PAUSE) {
    if ((int32_t) (now - this->settle_until_) >= 0) {
      ESP_LOGD(TAG, "resume block %d at seq %u", this->block_no_, this->resume_seq_);
      this->last_rx_ms_ = now;
      this->send_dl_block_(this->resume_seq_);
    }
    return;
  }
  if (this->state_ == BUL_PAUSE) {
    if ((int32_t) (now - this->settle_until_) >= 0) {
      this->state_ = BUL_RECV;
      this->last_rx_ms_ = now;
      this->ul_ack_("paused");
    }
    return;
  }
  if (this->state_ == IDLE) {
    if (this->step_i_ >= this->n_steps_ && this->started_ && this->round_ >= this->repeat_)
      return;
    if ((int32_t) (now - this->settle_until_) < 0)
      return;
    this->started_ = true;
    this->start_step_();
    return;
  }
  if (this->state_ == ABORT_SETTLE) {
    if ((int32_t) (now - this->settle_until_) >= 0)
      this->finish_(true, 0, "client-abort");
    return;
  }
  if (this->state_ == BUL_RECV && now - std::max(this->last_rx_ms_, this->ack_wait_ms_) > UL_SILENCE_MS) {
    this->timeouts_++;
    this->ul_ack_("silence");
    return;
  }
  if (now - this->last_rx_ms_ > RX_TIMEOUT_MS)
    this->finish_(false, 0, "timeout");
}

void BlkCli::start_step_() {
  if (this->step_i_ >= this->n_steps_) {
    ESP_LOGI(TAG, "DONE round=%u pass=%u fail=%u stim_sent=%u stim_fail=%u", (unsigned) this->round_,
             (unsigned) this->pass_, (unsigned) this->fail_, (unsigned) this->stim_count_, (unsigned) this->stim_fail_);
    this->round_++;
    if (this->round_ >= this->repeat_)
      return;
    this->step_i_ = 0;
  }
  this->st_ = &this->steps_[this->step_i_];
  // reset per-transfer state
  this->pos_ = this->block_start_ = 0;
  this->crc_ = 0;
  this->blksize_ = this->sent_in_block_ = this->last_len_ = 0;
  this->blk_min_ = 255;
  this->blk_max_ = this->blk_first_ = 0;
  this->block_no_ = 0;
  this->blocks_ = this->short_acks_ = this->resent_ = this->send_fail_ = this->timeouts_ = this->ooo_ = 0;
  this->frames_tx_ = 0;
  this->srv_crc_ = false;
  this->ul_size_ = 0;
  this->ul_got_ = 0;
  this->ul_have_last_ = false;
  this->bad_ = 0;
  this->first_bad_ = -1;
  this->toggle_ = 0;
  this->fault_hit_ = false;
  this->ack_wait_max_ = 0;
  this->seqlog_n_ = 0;
  this->seqlog_[0] = 0;
  this->last_rx_ms_ = millis();
  this->t_start_us_ = micros();
  const Step *s = this->st_;
  if (s->kind == BUL || s->kind == SUL) {
    // set the size of the upload source first (expedited download of a u32), not timed
    this->state_ = SIZE_WAIT;
    this->send8_(0x23, SIZE_INDEX & 0xFF, SIZE_INDEX >> 8, 0, s->size & 0xFF, (s->size >> 8) & 0xFF,
                 (s->size >> 16) & 0xFF, s->size >> 24);
    return;
  }
  this->begin_transfer_();
}

void BlkCli::begin_transfer_() {
  const Step *s = this->st_;
  this->t_start_us_ = micros();
  this->last_rx_ms_ = millis();
  switch (s->kind) {
    case BDL: {
      uint16_t crc = 0;
      for (uint32_t i = 0; i < s->size; i++) {
        uint8_t b = dl_pat(i);
        crc = crc16be(&b, 1, crc);
      }
      this->crc_ = crc;
      this->last_len_ = s->size % 7 == 0 ? 7 : s->size % 7;
      this->state_ = BDL_INIT;
      this->send8_(0xC0 | (s->crc ? 0x04 : 0) | 0x02, DL_INDEX & 0xFF, DL_INDEX >> 8, 0, s->size & 0xFF,
                   (s->size >> 8) & 0xFF, (s->size >> 16) & 0xFF, s->size >> 24);
      break;
    }
    case BUL:
      this->state_ = BUL_INIT;
      this->send8_(0xA0 | (s->crc ? 0x04 : 0), UL_INDEX & 0xFF, UL_INDEX >> 8, 0, s->blk, 0);
      break;
    case SDL:
      this->state_ = SDL_INIT;
      this->send8_(0x21, DL_INDEX & 0xFF, DL_INDEX >> 8, 0, s->size & 0xFF, (s->size >> 8) & 0xFF,
                   (s->size >> 16) & 0xFF, s->size >> 24);
      break;
    case SUL:
      this->state_ = SUL_INIT;
      this->send8_(0x40, UL_INDEX & 0xFF, UL_INDEX >> 8, 0);
      break;
  }
}

void BlkCli::finish_(bool ok, uint32_t abort, const char *why) {
  const Step *s = this->st_;
  uint32_t us = micros() - this->t_start_us_;
  bool pass;
  if (s->expect_abort != 0) {
    pass = abort == s->expect_abort && this->bad_ == 0;  // corrupt data before the abort still fails
  } else {
    pass = ok && abort == 0 && this->bad_ == 0;
  }
  if (pass && s->fault != F_NONE && !this->fault_hit_) {
    pass = false;
    why = "fault-not-injected";
  }
  if (pass) {
    this->pass_++;
  } else {
    this->fail_++;
  }
  uint32_t bps = us > 0 ? (uint32_t) ((uint64_t) s->size * 1000000ULL / us) : 0;
  ESP_LOGI(TAG,
           "RES %s %s why=%s size=%u us=%u Bps=%u blk=%u/%u/%u blocks=%u short=%u resent=%u tmo=%u ooo=%u bad=%u "
           "first_bad=%d crc=%04x srvcrc=%d abort=%08x sendfail=%u ackwait_max=%u frames_tx=%u round=%u pos=%u",
           pass ? LOG_STR_LITERAL("PASS") : LOG_STR_LITERAL("FAIL"), s->name, why, (unsigned) s->size, (unsigned) us,
           (unsigned) bps, this->blk_first_, this->blk_min_ == 255 ? 0 : this->blk_min_, this->blk_max_,
           (unsigned) this->blocks_, (unsigned) this->short_acks_, (unsigned) this->resent_, (unsigned) this->timeouts_,
           (unsigned) this->ooo_, (unsigned) this->bad_, (int) this->first_bad_, this->crc_, this->srv_crc_ ? 1 : 0,
           (unsigned) abort, (unsigned) this->send_fail_, (unsigned) this->ack_wait_max_, (unsigned) this->frames_tx_,
           (unsigned) this->round_, (unsigned) this->pos_);
  if (this->seqlog_n_ > 0 && (this->ooo_ > 0 || this->short_acks_ > 0 || this->timeouts_ > 0)) {
    ESP_LOGI(TAG, "SEQ %s %s", s->name, this->seqlog_);
  }
  this->state_ = IDLE;
  this->step_i_++;
  this->settle_until_ = millis() + 200;
}

void BlkCli::send_dl_block_(uint8_t from_seq) {
  const Step *s = this->st_;
  if (from_seq == 1) {
    this->block_start_ = this->pos_;
    this->sent_in_block_ = 0;
  }
  for (uint8_t seq = from_seq; seq <= this->blksize_ && this->pos_ < s->size; seq++) {
    if (s->fault == F_PAUSE && this->block_no_ == s->fa && seq == s->fb + 1 && from_seq == 1) {
      this->resume_seq_ = seq;
      this->fault_hit_ = true;
      this->state_ = BDL_PAUSE;
      this->settle_until_ = millis() + s->pause_ms;
      this->ack_wait_ms_ = millis();
      return;
    }
    uint32_t n = std::min<uint32_t>(7, s->size - this->pos_);
    bool last = this->pos_ + n == s->size;
    uint8_t d[8] = {0};
    d[0] = (last ? 0x80 : 0) | seq;
    for (uint32_t i = 0; i < n; i++)
      d[1 + i] = dl_pat(this->pos_ + i);
    this->pos_ += n;
    this->sent_in_block_ = seq;
    bool skip = (s->fault == F_DROP && this->block_no_ == s->fa && seq == s->fb) ||
                (s->fault == F_WITHHOLD && this->block_no_ == s->fa && (seq == this->blksize_ || last));
    if (skip) {
      this->fault_hit_ = true;
    } else {
      this->send_(d);
    }
  }
  if (from_seq == 1)
    this->ack_wait_ms_ = millis();
  this->state_ = BDL_ACK;
}

void BlkCli::stim_tick_() {
  // a PDO-like frame with a counter (twice per pass) and a heartbeat of node 0x30 every 100 ms
  for (int i = 0; i < 2; i++) {
    uint8_t d[4] = {uint8_t(this->stim_count_), uint8_t(this->stim_count_ >> 8), uint8_t(this->stim_count_ >> 16),
                    uint8_t(this->stim_count_ >> 24)};
    if (this->bus_->send_data(0x1B0, false, false, d, 4) == canbus::ERROR_OK) {
      this->stim_count_++;
    } else {
      this->stim_fail_++;
    }
  }
  const uint32_t now = millis();
  if (now - this->stim_hb_ms_ >= 100) {
    this->stim_hb_ms_ = now;
    uint8_t hb = 0x05;
    if (this->bus_->send_data(0x730, false, false, &hb, 1) != canbus::ERROR_OK)
      this->stim_fail_++;
  }
}

void BlkCli::send_sdl_seg_() {
  const Step *s = this->st_;
  uint32_t n = std::min<uint32_t>(7, s->size - this->pos_);
  bool last = this->pos_ + n == s->size;
  uint8_t d[8] = {0};
  d[0] = (this->toggle_ << 4) | ((7 - n) << 1) | (last ? 1 : 0);
  for (uint32_t i = 0; i < n; i++)
    d[1 + i] = dl_pat(this->pos_ + i);
  this->block_start_ = n;  // bytes of the pending segment
  this->send_(d);
}

void BlkCli::ul_accept_(const uint8_t *d, bool last) {
  if (last) {
    memcpy(this->ul_last_, d + 1, 7);
    this->ul_have_last_ = true;
    return;
  }
  for (int i = 0; i < 7; i++) {
    if (d[1 + i] != ul_pat(this->pos_ + i)) {
      if (this->first_bad_ < 0)
        this->first_bad_ = this->pos_ + i;
      this->bad_++;
    }
  }
  this->crc_ = crc16be(d + 1, 7, this->crc_);
  this->pos_ += 7;
}

void BlkCli::ul_ack_(const char *why) {
  const Step *s = this->st_;
  bool complete = this->ul_got_ == s->blk || this->ul_have_last_;
  if (!complete) {
    this->short_acks_++;
    ESP_LOGD(TAG, "short ack %u (%s) block %d", this->ul_got_, why, this->block_no_);
  }
  this->send8_(0xA2, this->ul_got_, s->blk);
  this->blocks_++;
  this->block_no_++;
  this->ul_got_ = 0;
  this->ack_wait_ms_ = millis();
  if (this->ul_have_last_) {
    this->state_ = BUL_END;
    return;
  }
  if (s->fault == F_ABORT && this->block_no_ - 1 == s->fa) {
    // an abort frame the bus refused leaves fault_hit_ false, so the step fails
    this->fault_hit_ = this->send8_(0x80, UL_INDEX & 0xFF, UL_INDEX >> 8, 0, 0x00, 0x00, 0x00, 0x08);
    this->state_ = ABORT_SETTLE;
    this->settle_until_ = millis() + 300;
  }
}

// an expected abort counts only for the transfer's own object, after the upload size was written; the rejection
// steps (no fault) must be refused at initiation, not after the server started; fault steps abort later.
// CANopenNode refuses an unknown command (0x05040001) with the index of the previous transfer, so that index is not
// checked.
void BlkCli::server_abort_(const uint8_t *d) {
  const uint32_t code = encode_value_le<uint32_t>(d + 4);
  const uint16_t index = d[1] | (d[2] << 8);
  const uint16_t want = (this->st_->kind == BUL || this->st_->kind == SUL) ? UL_INDEX : DL_INDEX;
  const bool reject = this->st_->expect_abort != 0 && this->st_->fault == F_NONE;
  const State init = this->st_->kind == BDL ? BDL_INIT : BUL_INIT;
  const bool stale_index = code == 0x05040001 && this->state_ == init;
  if (this->state_ == SIZE_WAIT || (index != want && !stale_index) || (reject && this->state_ != init)) {
    ESP_LOGW(TAG, "abort %08x for 0x%04x in state %u", (unsigned) code, index, this->state_);
    this->finish_(false, 0, "abort-wrong-phase");
    return;
  }
  this->finish_(false, code, "server-abort");
}

void BlkCli::on_frame_(const canbus::CanFrame &f) {
  if (f.use_extended_id || f.can_id != 0x580u + this->server_ || f.can_data_length_code < 8)
    return;
  const uint8_t *d = f.data;
  if (this->state_ == IDLE || this->state_ == ABORT_SETTLE)
    return;
  this->last_rx_ms_ = millis();
  const Step *s = this->st_;
  // an abort from the server ends any transfer (in BUL_RECV a segment can start with 0x80 = last + seq 0: invalid)
  if (d[0] == 0x80 && this->state_ != BUL_RECV) {
    this->server_abort_(d);
    return;
  }
  switch (this->state_) {
    case SIZE_WAIT:
      if (d[0] != 0x60) {
        this->finish_(false, 0, "size-write");
        return;
      }
      this->begin_transfer_();
      return;
    case BDL_INIT:
      if ((d[0] & 0xE3) != 0xA0) {
        this->finish_(false, 0, "bdl-init-resp");
        return;
      }
      this->srv_crc_ = (d[0] & 0x04) != 0;
      this->blksize_ = d[4];
      this->blk_first_ = this->blk_min_ = this->blk_max_ = d[4];
      if (this->blksize_ == 0 || this->blksize_ > 127) {
        this->finish_(false, 0, "bad-blksize");
        return;
      }
      this->send_dl_block_();
      return;
    case BDL_PAUSE:
    case BDL_ACK: {
      if ((d[0] & 0xE3) != 0xA2) {
        this->finish_(false, 0, "bdl-ack-resp");
        return;
      }
      uint8_t ackseq = d[1], nb = d[2];
      uint32_t w = millis() - this->ack_wait_ms_;
      this->ack_wait_max_ = std::max(this->ack_wait_max_, w);
      if (ackseq > this->sent_in_block_) {
        this->finish_(false, 0, "ack-too-high");
        return;
      }
      this->blocks_++;
      if (ackseq < this->sent_in_block_) {
        this->short_acks_++;
        this->resent_ += this->sent_in_block_ - ackseq;
        if (this->seqlog_n_ + 12 < sizeof(this->seqlog_)) {
          this->seqlog_n_ += snprintf(this->seqlog_ + this->seqlog_n_, sizeof(this->seqlog_) - this->seqlog_n_,
                                      "b%d:%u/%u ", this->block_no_, ackseq, this->sent_in_block_);
        }
      }
      this->pos_ = std::min<uint32_t>(this->block_start_ + ackseq * 7u, s->size);
      this->block_no_++;
      if (nb == 0 || nb > 127) {
        this->finish_(false, 0, "bad-blksize");
        return;
      }
      this->blksize_ = nb;
      this->blk_min_ = std::min(this->blk_min_, nb);
      this->blk_max_ = std::max(this->blk_max_, nb);
      if (s->fault == F_ABORT && this->block_no_ - 1 == s->fa) {
        this->fault_hit_ = this->send8_(0x80, DL_INDEX & 0xFF, DL_INDEX >> 8, 0, 0x00, 0x00, 0x00, 0x08);
        this->state_ = ABORT_SETTLE;
        this->settle_until_ = millis() + 300;
        return;
      }
      if (this->pos_ >= s->size) {
        this->state_ = BDL_END;
        if (s->fault == F_NOEND) {
          this->fault_hit_ = true;
          return;  // wait for the server's timeout abort
        }
        uint16_t crc = this->crc_;
        if (s->fault == F_BADCRC) {
          crc ^= 0x5A5A;
          this->fault_hit_ = true;
        }
        this->send8_(0xC1 | ((7 - this->last_len_) << 2), crc & 0xFF, crc >> 8);
        return;
      }
      this->send_dl_block_();
      return;
    }
    case BDL_END:
      if (d[0] != 0xA1) {
        this->finish_(false, 0, "bdl-end-resp");
        return;
      }
      if (s->crc && !this->srv_crc_) {
        this->finish_(false, 0, "crc-not-negotiated");
        return;
      }
      this->finish_(true, 0, "ok");
      return;
    case BUL_INIT: {
      if ((d[0] & 0xE1) != 0xC0) {
        this->finish_(false, 0, "bul-init-resp");
        return;
      }
      this->srv_crc_ = (d[0] & 0x04) != 0;
      this->ul_size_ = (d[0] & 0x02) ? (d[4] | (d[5] << 8) | (d[6] << 16) | (uint32_t(d[7]) << 24)) : 0;
      this->blk_first_ = this->blk_min_ = this->blk_max_ = s->blk;
      this->state_ = BUL_RECV;
      this->ack_wait_ms_ = millis();
      this->send8_(0xA3);
      return;
    }
    case BUL_RECV: {
      uint8_t seq = d[0] & 0x7F;
      bool last = (d[0] & 0x80) != 0;
      if (seq == 0) {  // abort (0x80); seqno 0 is not a segment
        this->server_abort_(d);
        return;
      }
      if (this->seqlog_n_ + 5 < sizeof(this->seqlog_)) {
        this->seqlog_n_ += snprintf(this->seqlog_ + this->seqlog_n_, sizeof(this->seqlog_) - this->seqlog_n_, "%u%s,",
                                    seq, last ? "L" : "");
      }
      bool ignore = s->fault == F_IGNORE && this->block_no_ == s->fa && seq == s->fb && !this->toggle_;
      if (ignore) {
        this->toggle_ = 1;
        this->fault_hit_ = true;
      }
      if (seq == this->ul_got_ + 1 && !ignore) {
        this->ul_accept_(d, last);
        this->ul_got_ = seq;
        if (seq == s->blk || last) {
          if (s->fault == F_PAUSE && this->block_no_ == s->fa && !last) {
            this->fault_hit_ = true;
            this->state_ = BUL_PAUSE;
            this->settle_until_ = millis() + s->pause_ms;
            return;
          }
          this->ul_ack_("block");
        }
      } else if (!ignore) {
        this->ooo_++;
      }
      return;
    }
    case BUL_END: {
      if ((d[0] & 0xE3) != 0xC1)
        return;  // a late segment of the last block
      uint8_t n = 7 - ((d[0] >> 2) & 7);
      for (uint8_t i = 0; i < n; i++) {
        if (this->ul_last_[i] != ul_pat(this->pos_ + i)) {
          if (this->first_bad_ < 0)
            this->first_bad_ = this->pos_ + i;
          this->bad_++;
        }
      }
      this->crc_ = crc16be(this->ul_last_, n, this->crc_);
      this->pos_ += n;
      uint16_t srv = d[1] | (d[2] << 8);
      const bool sent = this->send8_(0xA1);  // the server waits for this end confirmation
      bool ok = sent && this->pos_ == s->size && (this->ul_size_ == 0 || this->ul_size_ == s->size);
      if (s->crc && (!this->srv_crc_ || srv != this->crc_)) {
        ESP_LOGW(TAG, "CRC: negotiated %d server %04x client %04x", this->srv_crc_ ? 1 : 0, srv, this->crc_);
        ok = false;
      }
      this->finish_(ok, 0, ok ? "ok" : (sent ? "size-or-crc" : "end-confirm-tx"));
      return;
    }
    case SDL_INIT:
      if (d[0] != 0x60) {
        this->finish_(false, 0, "sdl-init-resp");
        return;
      }
      this->toggle_ = 0;
      this->state_ = SDL_SEG;
      this->send_sdl_seg_();
      return;
    case SDL_SEG: {
      if (d[0] != (0x20 | (this->toggle_ << 4))) {
        this->finish_(false, 0, "sdl-seg-resp");
        return;
      }
      this->pos_ += this->block_start_;
      this->toggle_ ^= 1;
      if (this->pos_ >= s->size) {
        this->finish_(true, 0, "ok");
        return;
      }
      this->send_sdl_seg_();
      return;
    }
    case SUL_INIT:
      if ((d[0] & 0xE2) != 0x40) {
        this->finish_(false, 0, "sul-init-resp");
        return;
      }
      this->ul_size_ = (d[0] & 0x01) ? (d[4] | (d[5] << 8) | (d[6] << 16) | (uint32_t(d[7]) << 24)) : 0;
      this->toggle_ = 0;
      this->state_ = SUL_SEG;
      this->send8_(0x60);
      return;
    case SUL_SEG: {
      if ((d[0] & 0xF0) != (this->toggle_ << 4)) {
        this->finish_(false, 0, "sul-seg-resp");
        return;
      }
      uint8_t n = 7 - ((d[0] >> 1) & 7);
      for (uint8_t i = 0; i < n; i++) {
        if (d[1 + i] != ul_pat(this->pos_ + i)) {
          if (this->first_bad_ < 0)
            this->first_bad_ = this->pos_ + i;
          this->bad_++;
        }
      }
      this->crc_ = crc16be(d + 1, n, this->crc_);
      this->pos_ += n;
      this->toggle_ ^= 1;
      if (d[0] & 0x01) {
        bool ok = this->pos_ == s->size && (this->ul_size_ == 0 || this->ul_size_ == s->size);
        this->finish_(ok, 0, ok ? "ok" : "size");
        return;
      }
      this->send8_(0x60 | (this->toggle_ << 4));
      return;
    }
    default:
      return;
  }
}

}  // namespace esphome::blkcli
