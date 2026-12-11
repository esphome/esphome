#pragma once

#include <cstdint>
#include <vector>

#include "esphome/components/spi/spi.h"

namespace esphome::nor_flash::testing {

class FakePin : public GPIOPin {
 public:
  void setup() override {}
  void pin_mode(gpio::Flags flags) override {}
  gpio::Flags get_flags() const override { return gpio::Flags::FLAG_NONE; }
  bool digital_read() override { return this->level; }
  void digital_write(bool value) override { this->level = value; }
  size_t dump_summary(char *buffer, size_t len) const override { return 0; }

  bool level{false};
};

/// A serial NOR flash chip seen through an SPI delegate, byte by byte.
class FakeChip : public spi::SPIDelegate {
 public:
  /// capacity_code is the third JEDEC ID byte: the size is 1 << capacity_code bytes.
  explicit FakeChip(uint8_t capacity_code = 20);

  void begin_transaction() override;
  void end_transaction() override;
  uint8_t transfer(uint8_t in) override;

  std::vector<uint8_t> data;
  uint8_t jedec_id[3]{0xC8, 0x40, 20};
  bool present{true};
  bool powered_down{true};
  // Status reads that report busy after each program or erase
  uint32_t busy_polls{3};
  // Status register bits other than busy and write enable, such as block protection
  uint8_t status_bits{0};
  // Never leaves busy, as a chip that has failed
  bool stuck_busy{false};
  // Commands other than a status read sent while busy
  uint32_t busy_violations{0};
  // Programs and erases refused because write enable was not set first
  uint32_t unlatched_writes{0};
  // Page programs that ran past the end of their page and wrapped
  uint32_t wrapped_programs{0};
  std::vector<uint8_t> commands;

  bool busy() const { return this->stuck_busy || this->busy_left_ != 0; }
  // Ends the write in progress at once
  void finish_write() { this->busy_left_ = 0; }
  // Busy for this many status reads, as after a write that the MCU did not wait for
  void start_busy(uint32_t polls) { this->busy_left_ = polls; }

 protected:
  void finish_command_();

  std::vector<uint8_t> frame_;
  uint32_t busy_left_{0};
  bool selected_{false};
  bool write_enabled_{false};
};

}  // namespace esphome::nor_flash::testing
