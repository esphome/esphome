#pragma once
#include <cstring>
#include "esphome/components/storage/block_device.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

namespace esphome::swapdisk {

// Test-only removable RAM disk. noinit (ESP32) keeps its contents across a software restart.
class SwapDisk : public storage::BlockDevice, public Component {
 public:
  SwapDisk(uint32_t block_size, uint32_t block_count, bool noinit) : block_count_(block_count), noinit_(noinit) {
    this->geometry_.block_size = block_size;
    this->geometry_.flags = storage::BLOCK_FLAG_REMOVABLE;
  }
  void setup() override;
  float get_setup_priority() const override { return setup_priority::HARDWARE; }
  void on_powerdown() override {
    if (this->powerdown_cb != nullptr)
      this->powerdown_cb(this);
  }
  void eject() {
    this->geometry_.block_count = 0;
    this->media_changed_();
  }
  void insert(bool wipe) {
    if (wipe)
      memset(this->data_, 0, this->bytes_());
    this->geometry_.block_count = this->block_count_;
    this->media_changed_();
  }
  uint8_t *data() { return this->data_; }
  uint32_t reads{0};
  uint32_t programs{0};
  uint32_t syncs{0};
  void (*powerdown_cb)(SwapDisk *){nullptr};

 protected:
  size_t bytes_() const { return static_cast<size_t>(this->geometry_.block_size) * this->block_count_; }
  storage::StorageError device_read(uint32_t block, uint32_t offset, void *buf, uint32_t len) override {
    this->reads++;
    memcpy(buf, this->data_ + static_cast<size_t>(block) * this->geometry_.block_size + offset, len);
    return storage::StorageError::STORAGE_ERROR_NONE;
  }
  storage::StorageError device_program(uint32_t block, uint32_t offset, const void *buf, uint32_t len) override {
    this->programs++;
    memcpy(this->data_ + static_cast<size_t>(block) * this->geometry_.block_size + offset, buf, len);
    return storage::StorageError::STORAGE_ERROR_NONE;
  }
  storage::StorageError device_sync() override {
    this->syncs++;
    return storage::StorageError::STORAGE_ERROR_NONE;
  }
  uint8_t *data_{nullptr};
  uint32_t block_count_;
  bool noinit_;
};

}  // namespace esphome::swapdisk
