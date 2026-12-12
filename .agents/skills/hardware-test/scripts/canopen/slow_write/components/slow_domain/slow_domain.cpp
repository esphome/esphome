#include "slow_domain.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::slow_domain {

static const char *const TAG = "slowd";

canopen::OdResult SlowDomain::od_write(canopen::OdStream stream, const void *buf, size_t count, size_t *done) {
  if (stream.offset() == 0) {
    if (this->bytes_ != 0) {
      ESP_LOGI(TAG, "SRVDL-INCOMPLETE idx=0x%04x bytes=%u chunks=%u crc32=%08x", this->index_, (unsigned) this->bytes_,
               (unsigned) this->xfer_chunks_, (unsigned) this->crc_);
    }
    this->bytes_ = 0;
    this->crc_ = 0;
    this->xfer_chunks_ = 0;
    this->stalls_ = 0;
    this->t0_ = millis();
  }
  this->xfer_chunks_++;
  if (this->stall_every_ != 0 && ++this->chunks_ % this->stall_every_ == 0) {
    this->stalls_++;
    delay(this->stall_ms_);
  }
  this->crc_ = crc32(this->crc_, static_cast<const uint8_t *>(buf), count);
  this->bytes_ += count;
  stream.set_offset(stream.offset() + count);
  *done = count;
  if (stream.size() == 0)
    return canopen::OdResult::OD_RESULT_PARTIAL;
  ESP_LOGI(TAG, "SRVDL idx=0x%04x bytes=%u size=%u chunks=%u stalls=%u crc32=%08x ms=%u", this->index_,
           (unsigned) this->bytes_, (unsigned) stream.size(), (unsigned) this->xfer_chunks_, (unsigned) this->stalls_,
           (unsigned) this->crc_, (unsigned) (millis() - this->t0_));
  this->bytes_ = 0;
  return canopen::OdResult::OD_RESULT_OK;
}

}  // namespace esphome::slow_domain
