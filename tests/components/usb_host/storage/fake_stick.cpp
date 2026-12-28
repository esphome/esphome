#include "../fake_stick.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::usb_host::testing {

static constexpr uint32_t MAX_BULK = 8192;

FakeStick::FakeStick(uint16_t packet_size, uint32_t block_size, uint32_t block_count)
    : disk(static_cast<size_t>(block_size) * block_count),
      block_size(block_size),
      block_count(block_count),
      transfer_buffer_(MAX_BULK),
      packet_size_(packet_size) {
  this->buffer_ = this->transfer_buffer_.data();
  uint32_t value = 1;
  for (auto &byte : this->disk) {
    value = value * 1103515245 + 12345;
    byte = value >> 16;
  }
}

void FakeStick::plug_in() {
  this->present = true;
  this->phase_ = Phase::PHASE_COMMAND;
  this->halted_[0] = this->halted_[1] = false;
  this->start_device_(this->packet_size_, MAX_BULK);
}

void FakeStick::unplug() {
  this->present = false;
  this->drop_media_();
}

void FakeStick::swap_media() {
  for (auto &byte : this->disk)
    byte = ~byte;
  this->attention = true;
}

uint32_t FakeStick::run_probe(int steps) {
  uint32_t next = 1;
  for (int i = 0; i != steps && next != 0; i++) {
    next = this->probe_();
    delay(next);
  }
  return next;
}

bool FakeStick::take_(Fault fault) {
  const bool moves_blocks = this->command_block_[0] == 0x28 || this->command_block_[0] == 0x2A;
  if (this->fault != fault || !moves_blocks)
    return false;
  this->fault = Fault::FAULT_NONE;
  return true;
}

void FakeStick::refuse_(uint8_t key, uint8_t code, bool deferred) {
  this->status_ = 1;
  this->key_ = key;
  this->code_ = code;
  this->deferred_ = deferred;
}

TransferResult FakeStick::stall_(bool in) {
  this->halted_[in] = true;
  return TransferResult::TRANSFER_RESULT_STALL;
}

void FakeStick::start_command_() {
  const uint8_t *command = this->command_block_;
  this->status_ = 0;
  this->residue_ = 0;
  this->position_ = 0;
  this->data_.assign(this->length_, 0);
  switch (command[0]) {
    case 0x03:  // REQUEST SENSE
      this->data_[0] = this->deferred_ ? 0x71 : 0x70;
      this->data_[2] = this->key_;
      this->data_[12] = this->code_;
      return;
    case 0x12:  // INQUIRY
      this->data_[0] = this->type;
      this->residue_ = this->padded_inquiry ? 8 : 0;
      return;
    default:
      break;
  }
  if (command[0] == 0x1A && this->swap_at_mode_sense) {
    this->swap_at_mode_sense = false;
    this->attention = true;
  }
  if (this->attention) {
    this->attention = false;
    this->refuse_(6, 0x28);
    return;
  }
  if (this->was_reset) {
    this->was_reset = false;
    this->refuse_(6, 0x29);
    return;
  }
  if (!this->has_card) {
    this->refuse_(2, 0x3A);
    return;
  }
  if (this->not_ready > 0) {
    this->not_ready--;
    this->refuse_(2, 0x04);
    return;
  }
  if (this->deferred_error) {
    this->deferred_error = false;
    this->refuse_(3, 0x0C, true);
    return;
  }
  switch (command[0]) {
    case 0x00:  // TEST UNIT READY
      return;
    case 0x1A:  // MODE SENSE
      this->mode_senses++;
      if (this->has_mode_sense) {
        this->data_[2] = this->write_protected ? 0x80 : 0;
      } else {
        this->refuse_(5, 0x20);
      }
      return;
    case 0x25:  // READ CAPACITY
      put_be32(&this->data_[0], this->block_count - 1 + this->last_block_offset);
      put_be32(&this->data_[4], this->block_size);
      return;
    case 0x35:  // SYNCHRONIZE CACHE
      if (this->sync_error != 0) {
        this->refuse_(5, this->sync_error);
      } else if (this->has_sync) {
        this->syncs++;
      } else {
        this->refuse_(5, 0x20);
      }
      return;
    case 0x28:  // READ
    case 0x2A:  // WRITE
      break;
    default:
      ADD_FAILURE() << "Unknown command " << static_cast<int>(command[0]);
      return;
  }
  const uint32_t first = encode_uint32(command[2], command[3], command[4], command[5]);
  const uint32_t count = encode_uint16(command[7], command[8]);
  ASSERT_EQ(count * this->block_size, this->length_);
  ASSERT_LE(count, 128u);
  ASSERT_LE(first + count, this->block_count);
  if (this->broken || this->take_(Fault::FAULT_MEDIUM_ERROR)) {
    this->refuse_(3, 0x11);
  } else if (command[0] == 0x2A && (this->write_protected || this->take_(Fault::FAULT_WRITE_PROTECT))) {
    this->refuse_(7, 0x27);
  } else if (command[0] == 0x28) {
    memcpy(this->data_.data(), this->block(first), this->length_);
  }
}

TransferResult FakeStick::transfer(bool in, uint32_t len, uint32_t timeout_ms) {
  EXPECT_GT(len, 0u);
  EXPECT_LE(len, MAX_BULK);
  EXPECT_FALSE(this->halted_[in]);
  if (in) {
    EXPECT_EQ(len % this->packet_size_, 0u);
  }
  this->transferred_ = 0;
  if (!this->present)
    return TransferResult::TRANSFER_RESULT_FAILED;
  const bool started = this->phase_ != Phase::PHASE_COMMAND;
  if (this->silent || (started && this->silent_capacity && this->command_block_[0] == 0x25) ||
      (started && this->silent_mode_sense && this->command_block_[0] == 0x1A) ||
      (started && this->take_(Fault::FAULT_NO_ANSWER))) {
    delay(timeout_ms);
    return TransferResult::TRANSFER_RESULT_FAILED;
  }
  switch (this->phase_) {
    case Phase::PHASE_COMMAND: {
      EXPECT_FALSE(in);
      EXPECT_EQ(len, 31u);
      EXPECT_EQ(memcmp(this->buffer_, "USBC", 4), 0);
      memcpy(&this->tag_, this->buffer_ + 4, 4);
      memcpy(&this->length_, this->buffer_ + 8, 4);
      this->data_in_ = (this->buffer_[12] & 0x80) != 0;
      memcpy(this->command_block_, this->buffer_ + 15, sizeof(this->command_block_));
      if (this->take_(Fault::FAULT_STALL_COMMAND))
        return this->stall_(false);
      this->start_command_();
      this->phase_ = this->length_ != 0 ? Phase::PHASE_DATA : Phase::PHASE_STATUS;
      this->transferred_ = len;
      return TransferResult::TRANSFER_RESULT_OK;
    }
    case Phase::PHASE_DATA:
      return this->move_data_(in, len);
    default:
      EXPECT_TRUE(in);
      return this->send_status_();
  }
}

TransferResult FakeStick::move_data_(bool in, uint32_t len) {
  EXPECT_EQ(in, this->data_in_);
  if (this->take_(Fault::FAULT_BUS_ERROR))
    return TransferResult::TRANSFER_RESULT_FAILED;
  if (this->take_(Fault::FAULT_STALL_DATA))
    this->refuse_(3, 0x11);
  const uint32_t left = this->length_ - this->position_;
  if (this->status_ != 0) {
    this->residue_ = left;
    this->phase_ = Phase::PHASE_STATUS;
    return this->stall_(in);
  }
  uint32_t part = std::min(len, left);
  // Replies that are shorter than what was asked for
  uint32_t reply_length = this->length_;
  if (this->command_block_[0] == 0x03) {
    reply_length = this->sense_length;
  } else if (this->command_block_[0] == 0x1A) {
    reply_length = 4;
  }
  if (reply_length < part) {
    part = reply_length;
    this->phase_ = Phase::PHASE_STATUS;
    this->residue_ = left - part;
  }
  if (in && this->take_(Fault::FAULT_SHORT_DATA)) {
    part = part / 2 + 1;
    this->phase_ = Phase::PHASE_STATUS;
    this->residue_ = left - part;
  }
  if (in) {
    if (this->take_(Fault::FAULT_PADDED_DATA)) {
      memset(&this->data_[this->length_ - this->block_size], 0, this->block_size);
      this->residue_ = this->block_size;
    }
    memcpy(this->buffer_, &this->data_[this->position_], part);
  } else {
    memcpy(&this->data_[this->position_], this->buffer_, part);
  }
  this->position_ += part;
  this->transferred_ = part;
  if (this->position_ == this->length_) {
    this->phase_ = Phase::PHASE_STATUS;
    if (!in) {
      if (this->take_(Fault::FAULT_WRITE_FAILED)) {
        this->refuse_(3, 0x0C);
      } else {
        const uint8_t *command = this->command_block_;
        const uint32_t first = encode_uint32(command[2], command[3], command[4], command[5]);
        memcpy(&this->disk[first * this->block_size], this->data_.data(), this->length_);
      }
    }
  }
  return TransferResult::TRANSFER_RESULT_OK;
}

TransferResult FakeStick::send_status_() {
  if (this->take_(Fault::FAULT_STALL_STATUS))
    return this->stall_(true);
  if (this->take_(Fault::FAULT_EMPTY_PACKET))
    return TransferResult::TRANSFER_RESULT_OK;
  uint32_t signature = 0x53425355;
  uint32_t tag = this->tag_;
  if (this->take_(Fault::FAULT_BAD_SIGNATURE))
    signature++;
  if (this->take_(Fault::FAULT_OLD_TAG))
    tag--;
  const uint32_t residue = this->bogus_residue ? this->length_ : this->residue_;
  memcpy(this->buffer_, &signature, 4);
  memcpy(this->buffer_ + 4, &tag, 4);
  memcpy(this->buffer_ + 8, &residue, 4);
  this->buffer_[12] = this->status_;
  this->transferred_ = 13;
  this->phase_ = Phase::PHASE_COMMAND;
  return TransferResult::TRANSFER_RESULT_OK;
}

bool FakeStick::clear_halt(bool in) {
  this->halted_[in] = false;
  return this->present && !this->silent;
}

void FakeStick::reset_transport() {
  this->resets++;
  this->phase_ = Phase::PHASE_COMMAND;
  this->clear_halt(true);
  this->clear_halt(false);
}

}  // namespace esphome::usb_host::testing
