#include "fake_chip.h"

#include <algorithm>

namespace esphome::nor_flash::testing {

static constexpr uint32_t PAGE = 256;
static constexpr uint32_t SECTOR = 4096;

FakeChip::FakeChip(uint8_t capacity_code) {
  this->jedec_id[2] = capacity_code;
  // A real chip of more than 16 MiB is not stored, so only the reachable part is kept
  this->data.assign(1UL << std::min<uint8_t>(capacity_code, 24), 0xFF);
}

void FakeChip::begin_transaction() {
  this->selected_ = true;
  this->frame_.clear();
}

void FakeChip::end_transaction() {
  if (this->selected_ && !this->frame_.empty())
    this->finish_command_();
  this->selected_ = false;
}

static uint32_t address_of(const std::vector<uint8_t> &frame) {
  return (uint32_t(frame[1]) << 16) | (uint32_t(frame[2]) << 8) | frame[3];
}

uint8_t FakeChip::transfer(uint8_t in) {
  if (!this->selected_ || !this->present)
    return 0xFF;
  this->frame_.push_back(in);
  const size_t pos = this->frame_.size() - 1;
  const uint8_t cmd = this->frame_[0];
  if (pos == 0) {
    this->commands.push_back(cmd);
    if (cmd != 0x05 && this->busy())
      this->busy_violations++;
    return 0xFF;
  }
  if (this->powered_down)
    return 0xFF;
  switch (cmd) {
    case 0x9F:
      // A busy chip ignores the command
      return pos <= 3 && !this->busy() ? this->jedec_id[pos - 1] : 0xFF;
    case 0x05: {
      const uint8_t status = this->status_bits | (this->busy() ? 0x01 : 0x00) | (this->write_enabled_ ? 0x02 : 0x00);
      if (this->busy_left_ != 0)
        this->busy_left_--;
      return status;
    }
    case 0x0B:
      // Command, three address bytes and a dummy byte come before the data
      if (pos >= 5)
        return this->data[(address_of(this->frame_) + pos - 5) % this->data.size()];
      return 0xFF;
    default:
      return 0xFF;
  }
}

void FakeChip::finish_command_() {
  const uint8_t cmd = this->frame_[0];
  if (cmd == 0xAB) {
    this->powered_down = false;
    return;
  }
  if (this->powered_down || this->busy())
    return;
  switch (cmd) {
    case 0xB9:
      this->powered_down = true;
      break;
    case 0x06:
      this->write_enabled_ = true;
      break;
    case 0x02: {
      if (!this->write_enabled_) {
        this->unlatched_writes++;
        break;
      }
      const uint32_t address = address_of(this->frame_) % this->data.size();
      const uint32_t page = address - address % PAGE;
      const size_t len = this->frame_.size() - 4;
      if (address % PAGE + len > PAGE)
        this->wrapped_programs++;
      for (size_t i = 0; i != len; i++) {
        // Programming can only clear bits; past the page end it wraps to the page start
        this->data[page + (address % PAGE + i) % PAGE] &= this->frame_[4 + i];
      }
      this->write_enabled_ = false;
      this->busy_left_ = this->busy_polls;
      break;
    }
    case 0x20: {
      if (!this->write_enabled_) {
        this->unlatched_writes++;
        break;
      }
      const uint32_t sector = (address_of(this->frame_) % this->data.size()) / SECTOR * SECTOR;
      std::fill_n(this->data.begin() + sector, SECTOR, 0xFF);
      this->write_enabled_ = false;
      this->busy_left_ = this->busy_polls;
      break;
    }
    default:
      break;
  }
}

}  // namespace esphome::nor_flash::testing
