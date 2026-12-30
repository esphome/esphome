#include "iso_dep.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include <algorithm>
#include <cstring>

namespace esphome::st25r {

ESPHOME_LOG_TAG(TAG, "st25r.iso_dep");

static constexpr size_t CRC_SIZE = 2;

// Protocol control byte, ISO 14443-4 section 7.1
static constexpr uint8_t PCB_I_BLOCK = 0x02;
static constexpr uint8_t PCB_CHAINING = 0x10;
static constexpr uint8_t PCB_BLOCK_NUMBER = 0x01;
static constexpr uint8_t PCB_R_ACK = 0xA2;
static constexpr uint8_t PCB_R_NAK = 0xB2;
static constexpr uint8_t PCB_S_WTX = 0xF2;

static constexpr bool is_i_block(uint8_t pcb) { return (pcb & 0xE2) == PCB_I_BLOCK; }
static constexpr bool is_r_ack(uint8_t pcb) { return (pcb & 0xF6) == PCB_R_ACK; }

// Waiting time a tag may ask for in one exchange. Counting requests instead would cut off slow
// tags in a weak field, which ask more often for the same work.
static constexpr uint32_t WAIT_BUDGET_MS = 5000;
// Tags in use answer later than the waiting time they declare
static constexpr uint32_t MIN_FRAME_WAIT_MS = 309;
static constexpr uint32_t MAX_FRAME_WAIT_MS = 4949;
static constexpr uint8_t MAX_RECOVERIES = 3;
static constexpr uint8_t MAX_SILENT_RECOVERIES = 1;

IsoDep::Result IsoDep::transceive_(std::span<const uint8_t> frame, uint32_t timeout_ms) {
  size_t len = 0;
  this->rx_len_ = 0;
  if (!this->iso_dep_transceive(frame, this->rx_, len, timeout_ms))
    return Result::RESULT_SILENT;
  if (len <= CRC_SIZE)
    return Result::RESULT_DAMAGED;
  len -= CRC_SIZE;
  if (crc16(this->rx_, len, 0x6363, 0x8408) != encode_uint16(this->rx_[len + 1], this->rx_[len]))
    return Result::RESULT_DAMAGED;
  this->rx_len_ = len;
  return Result::RESULT_OK;
}

bool IsoDep::activate_() {
  // RATS: this reader accepts frames of 64 bytes, card identifier 0
  static constexpr uint8_t RATS[] = {0xE0, 0x50};
  static constexpr uint8_t FRAME_SIZES[] = {16, 24, 32, 40, 48, 64};

  this->block_number_ = 0;
  if (this->transceive_(RATS, MIN_FRAME_WAIT_MS) != Result::RESULT_OK || this->rx_[0] != this->rx_len_)
    return false;

  // Answer: length, format byte, then the interface bytes the format byte announces
  uint8_t frame_size = 32;
  uint8_t wait_exponent = 4;
  uint8_t guard_exponent = 0;
  if (this->rx_len_ > 1) {
    const uint8_t format = this->rx_[1];
    frame_size = FRAME_SIZES[std::min<size_t>(format & 0x0F, sizeof(FRAME_SIZES) - 1)];
    const uint8_t tb_index = (format & 0x10) ? 3 : 2;
    if ((format & 0x20) && tb_index < this->rx_len_) {
      const uint8_t tb = this->rx_[tb_index];
      if ((tb >> 4) < 15)
        wait_exponent = tb >> 4;
      if ((tb & 0x0F) < 15)
        guard_exponent = tb & 0x0F;
    }
  }
  this->max_info_ = frame_size - 1 - CRC_SIZE;
  // Both times are 302 us * 2^exponent. The guard time is what the tag needs before the first block.
  if (guard_exponent != 0) {
    const uint32_t guard_ms = (302UL << guard_exponent) / 1000 + 1;
    const uint32_t start = millis();
    // In steps, because the longest guard time is close to the watchdog timeout
    for (uint32_t waited = 0; waited < guard_ms; waited = millis() - start) {
      App.feed_wdt();
      delay(std::min<uint32_t>(guard_ms - waited, 100));
    }
  }
  this->frame_wait_ms_ = std::max<uint32_t>(MIN_FRAME_WAIT_MS, (302UL << wait_exponent) / 1000 + 1);
  ESP_LOGV(TAG, "Activated: frame size %u, waiting time %u ms", frame_size, this->frame_wait_ms_);
  return true;
}

// Sends one block and leaves the tag's answer to it in rx_, after granting the extra time the tag
// asks for and recovering from damaged or lost frames (ISO 14443-4 section 7.5.5).
bool IsoDep::send_block_(std::span<const uint8_t> block, uint32_t start) {
  const bool acknowledging = is_r_ack(block[0]);
  const uint8_t number = block[0] & PCB_BLOCK_NUMBER;
  uint8_t control[2];
  std::span<const uint8_t> frame = block;
  uint32_t timeout_ms = this->frame_wait_ms_;
  uint8_t recoveries = 0;
  uint8_t silent_recoveries = 0;

  while (true) {
    const Result result = this->transceive_(frame, timeout_ms);
    timeout_ms = this->frame_wait_ms_;

    if (result != Result::RESULT_OK) {
      if (++recoveries > MAX_RECOVERIES ||
          (result == Result::RESULT_SILENT && ++silent_recoveries > MAX_SILENT_RECOVERIES)) {
        ESP_LOGW(TAG, "%s",
                 result == Result::RESULT_SILENT ? LOG_STR_LITERAL("Tag stopped answering")
                                                 : LOG_STR_LITERAL("Answers arrive damaged"));
        return false;
      }
      control[0] = (acknowledging ? PCB_R_ACK : PCB_R_NAK) | number;
      frame = {control, 1};
      continue;
    }

    const uint8_t pcb = this->rx_[0];
    if (pcb == PCB_S_WTX && this->rx_len_ == 2) {
      if (millis() - start >= WAIT_BUDGET_MS) {
        ESP_LOGW(TAG, "Tag needs more than %u ms", static_cast<unsigned>(WAIT_BUDGET_MS));
        return false;
      }
      const uint8_t multiplier = this->rx_[1] & 0x3F;
      timeout_ms = std::min<uint32_t>(this->frame_wait_ms_ * std::max<uint8_t>(multiplier, 1), MAX_FRAME_WAIT_MS);
      control[0] = PCB_S_WTX;
      control[1] = multiplier;
      frame = control;
      continue;
    }

    // An acknowledgement with the other block number means the tag never received the block
    if (is_r_ack(pcb) && !acknowledging && (pcb & PCB_BLOCK_NUMBER) != number) {
      if (++recoveries > MAX_RECOVERIES) {
        ESP_LOGW(TAG, "Tag does not receive the command");
        return false;
      }
      frame = block;
      continue;
    }
    if (is_i_block(pcb) || is_r_ack(pcb))
      return true;
    ESP_LOGW(TAG, "Unexpected block 0x%02X", pcb);
    return false;
  }
}

size_t IsoDep::exchange_(std::span<const uint8_t> apdu, std::span<uint8_t> response) {
  if (apdu.empty())
    return 0;
  const uint32_t start = millis();
  uint8_t block[MAX_FRAME_SIZE];

  while (true) {
    const size_t info_len = std::min<size_t>(apdu.size(), this->max_info_);
    const bool more = info_len < apdu.size();
    block[0] = PCB_I_BLOCK | this->block_number_ | (more ? PCB_CHAINING : 0);
    memcpy(block + 1, apdu.data(), info_len);
    if (!this->send_block_({block, info_len + 1}, start))
      return 0;
    apdu = apdu.subspan(info_len);
    if (!more)
      break;
    if (!is_r_ack(this->rx_[0])) {
      ESP_LOGW(TAG, "Tag answered before the end of the command");
      return 0;
    }
    this->block_number_ ^= 1;
  }

  size_t response_len = 0;
  while (is_i_block(this->rx_[0])) {
    const size_t info_len = this->rx_len_ - 1;
    if (info_len > response.size() - response_len) {
      ESP_LOGW(TAG, "Response does not fit in %u bytes", static_cast<unsigned>(response.size()));
      return 0;
    }
    memcpy(response.data() + response_len, this->rx_ + 1, info_len);
    response_len += info_len;
    // The block number of the tag is not checked: phones do not always follow the toggle rule
    this->block_number_ ^= 1;
    if (!(this->rx_[0] & PCB_CHAINING))
      return response_len;
    if (info_len == 0)
      return 0;  // Would never end
    block[0] = PCB_R_ACK | this->block_number_;
    if (!this->send_block_({block, 1}, start))
      return 0;
  }
  ESP_LOGW(TAG, "Tag acknowledged but sent no answer");
  return 0;
}

}  // namespace esphome::st25r
