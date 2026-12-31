#pragma once

#ifdef USE_ESP32

#include <esp_partition.h>

#include "esphome/components/storage/block_device.h"
#include "esphome/core/component.h"

namespace esphome::internal_flash {

/// A block device on a data partition in the chip's own flash. Each block is one erase unit.
class InternalFlash final : public storage::BlockDevice, public Component {
 public:
  explicit InternalFlash(const char *label) : label_(label) {}

  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::HARDWARE; }

 protected:
  storage::StorageError device_read(uint32_t block, uint32_t offset, void *buf, uint32_t len) override;
  storage::StorageError device_program(uint32_t block, uint32_t offset, const void *buf, uint32_t len) override;
  storage::StorageError device_erase(uint32_t block, uint32_t count) override;
#ifdef OTA_PARTITION_TABLE_CALLBACK_COUNT
  void drop_partition_();
#endif

  const esp_partition_t *partition_{nullptr};
  const char *label_;
};

}  // namespace esphome::internal_flash

#endif  // USE_ESP32
