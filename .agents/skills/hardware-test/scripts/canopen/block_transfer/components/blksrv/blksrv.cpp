#include "blksrv.h"

#include <algorithm>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::blksrv {

static const char *const TAG = "blksrv";
using canopen::OD_READ;
using canopen::OD_READ_WRITE;
using canopen::OD_WRITE;

OdResult Sink::od_write(OdStream s, const void *buf, size_t count, size_t *done) {
  size_t off = s.offset();
  if (off == 0) {
    this->n = 0;
    this->bad = 0;
    this->chunks = 0;
    this->crc = 0;
    this->first_bad = -1;
    this->starts++;
    this->t0 = millis();
  }
  const auto *in = static_cast<const uint8_t *>(buf);
  for (size_t i = 0; i < count; i++) {
    if (in[i] != dl_pat(this->n + i)) {
      if (this->first_bad < 0)
        this->first_bad = this->n + i;
      this->bad++;
    }
  }
  this->crc = crc16be(in, count, this->crc);
  this->n += count;
  this->chunks++;
  *done = count;
  if (s.size() != 0 && off + count >= s.size()) {
    this->done_count++;
    ESP_LOGI(TAG, "SRVDL #%u n=%u size=%u crc=%04x bad=%u first_bad=%d chunks=%u starts=%u ms=%u",
             (unsigned) this->done_count, (unsigned) this->n, (unsigned) s.size(), this->crc, (unsigned) this->bad,
             (int) this->first_bad, (unsigned) this->chunks, (unsigned) this->starts, (unsigned) (millis() - this->t0));
    s.set_offset(0);
    return OdResult::OD_RESULT_OK;
  }
  s.set_offset(off + count);
  return OdResult::OD_RESULT_PARTIAL;
}

OdResult Source::od_read(OdStream s, void *buf, size_t count, size_t *done) {
  size_t off = s.offset();
  if (off == 0) {
    this->size = *this->size_ptr;
    this->chunks = 0;
    s.set_size(this->size);
  }
  size_t n = std::min<size_t>(count, this->size - off);
  auto *out = static_cast<uint8_t *>(buf);
  for (size_t i = 0; i < n; i++)
    out[i] = ul_pat(off + i);
  *done = n;
  this->chunks++;
  if (off + n < this->size) {
    s.set_offset(off + n);
    return OdResult::OD_RESULT_PARTIAL;
  }
  this->done_count++;
  ESP_LOGI(TAG, "SRVUL #%u size=%u chunks=%u", (unsigned) this->done_count, (unsigned) this->size,
           (unsigned) this->chunks);
  s.set_offset(0);
  return OdResult::OD_RESULT_OK;
}

void BlkSrv::on_pdo_(void *ctx, uint32_t, const uint8_t *data, uint8_t len) {
  auto *s = static_cast<BlkSrv *>(ctx);
  uint32_t v = data[0] | (data[1] << 8) | (data[2] << 16) | (uint32_t(data[3]) << 24);
  if (s->pdo_seen_ && v != s->pdo_last_ + 1) {
    s->pdo_gaps_++;
    if (v > s->pdo_last_)
      s->pdo_lost_ += v - s->pdo_last_ - 1;
  }
  s->pdo_seen_ = true;
  s->pdo_last_ = v;
  s->pdo_rx_++;
}
void BlkSrv::on_hb_(void *ctx, uint32_t, const uint8_t *, uint8_t) { static_cast<BlkSrv *>(ctx)->hb_rx_++; }

void BlkSrv::log_stim_() {
  ESP_LOGI(TAG, "STIM pdo_rx=%u pdo_last=%u gaps=%u lost=%u hb_rx=%u", (unsigned) this->pdo_rx_,
           (unsigned) this->pdo_last_, (unsigned) this->pdo_gaps_, (unsigned) this->pdo_lost_, (unsigned) this->hb_rx_);
}

void BlkSrv::setup() {
  if (this->listen_ != nullptr) {
    this->listen_->add_frame_listener(this->fl_);
    this->listen_->add_frame_listener(this->fl_hb_);
    this->set_interval(2000, [this]() { this->log_stim_(); });
  }
  auto &od = this->hub_->get_od();
  od.add_var(0x3000, OD_WRITE, nullptr, 0);
  od.set_object(0x3000, &this->sink_);
  od.add_var(0x3001, OD_READ_WRITE, &this->ul_size_, 4);
  this->src_.size_ptr = &this->ul_size_;
  od.add_var(0x3100, OD_READ, nullptr, 0);
  od.set_object(0x3100, &this->src_);
  ESP_LOGI(TAG, "SRVREADY");
}

}  // namespace esphome::blksrv
