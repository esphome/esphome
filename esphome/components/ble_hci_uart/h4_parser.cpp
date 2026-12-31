#include "h4_parser.h"

#include "esphome/core/helpers.h"

namespace esphome::ble_hci_uart {

size_t H4Parser::feed(uint8_t byte) {
  if (this->skip_ != 0) {
    this->skip_--;
    return 0;
  }
  if (this->len_ == 0 && byte != H4_EVENT && byte != H4_ACL)
    return 0;  // not a packet start: skip until one appears
  this->buf_[this->len_++] = byte;
  const size_t header = this->buf_[0] == H4_EVENT ? 3 : 5;  // including the type byte
  if (this->len_ < header)
    return 0;
  const size_t total = header + (header == 3 ? this->buf_[2] : encode_uint16(this->buf_[4], this->buf_[3]));
  if (total > MAX_PACKET) {
    // Too big to hold: its payload must not be read as packets
    this->skip_ = total - header;
    this->len_ = 0;
    return 0;
  }
  if (this->len_ < total)
    return 0;
  this->len_ = 0;
  return total;
}

void H4Parser::reset() { this->len_ = this->skip_ = 0; }

bool H4Parser::partial() const { return this->len_ != 0 || this->skip_ != 0; }

uint8_t *H4Parser::data() { return this->buf_; }

}  // namespace esphome::ble_hci_uart
