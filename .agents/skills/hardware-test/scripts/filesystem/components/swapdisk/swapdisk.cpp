#include "swapdisk.h"
#include "esphome/core/log.h"
#ifdef SWAPDISK_NOINIT_SIZE
#include <esp_attr.h>
static __NOINIT_ATTR uint8_t NOINIT_BUF[SWAPDISK_NOINIT_SIZE];  // NOLINT
#endif

namespace esphome::swapdisk {
static const char *const TAG = "swapdisk";

void SwapDisk::setup() {
#ifdef SWAPDISK_NOINIT_SIZE
  if (this->noinit_) {
    this->data_ = NOINIT_BUF;
  }
#endif
  if (this->data_ == nullptr) {
    RAMAllocator<uint8_t> allocator(RAMAllocator<uint8_t>::ALLOC_INTERNAL);
    this->data_ = allocator.allocate(this->bytes_());
    if (this->data_ == nullptr) {
      this->mark_failed(LOG_STR("Not enough memory"));
      return;
    }
    memset(this->data_, 0, this->bytes_());
  }
  this->geometry_.block_count = this->block_count_;
  this->media_changed_();
  ESP_LOGI(TAG, "swapdisk %u blocks noinit=%d gen=%u", (unsigned) this->block_count_, this->noinit_,
           (unsigned) this->get_media_generation());
}

}  // namespace esphome::swapdisk
