#include "decoder.h"

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::bthome {

ESPHOME_LOG_TAG(TAG, "bthome");

float BTHomeObject::scaling_factor() const { return bthome_scaling_factor(this->type); }

bool BTHomeObject::is_signed() const { return bthome_is_signed(this->type); }

uint32_t BTHomeObject::as_uint() const {
  switch (this->length) {
    case sizeof(uint8_t):
      return this->data[0];
    case sizeof(uint16_t):
      return encode_value_le<uint16_t>(this->data);
    case detail::UINT24_SIZE:
      return encode_uint24(this->data[2], this->data[1], this->data[0]);
    case sizeof(uint32_t):
      return encode_value_le<uint32_t>(this->data);
    default:
      return 0;
  }
}

int32_t BTHomeObject::as_int() const {
  switch (this->length) {
    case sizeof(int8_t):
      return encode_value_le<int8_t>(this->data);
    case sizeof(int16_t):
      return encode_value_le<int16_t>(this->data);
    case detail::UINT24_SIZE:
      return sign_extend<detail::UINT24_BITS>(encode_uint24(this->data[2], this->data[1], this->data[0]));
    case sizeof(int32_t):
      return encode_value_le<int32_t>(this->data);
    default:
      return 0;
  }
}

float BTHomeObject::as_float() const {
  return this->scaling_factor() * (this->is_signed() ? float(this->as_int()) : float(this->as_uint()));
}

bool BTHomeObject::as_bool() const { return this->as_uint() != 0; }

StringRef BTHomeObject::as_string() const { return StringRef((const char *) this->data, this->length); }

BTHomePayloadDecoder::Iterator::Iterator(const uint8_t *ptr, size_t remaining) : ptr_(ptr), remaining_(remaining) {
  this->parse_next_();
}

BTHomeObject BTHomePayloadDecoder::Iterator::operator*() const { return this->current_obj_; }

BTHomePayloadDecoder::Iterator &BTHomePayloadDecoder::Iterator::operator++() {
  this->parse_next_();
  return *this;
}

bool BTHomePayloadDecoder::Iterator::operator!=(const Iterator &other) const { return this->ptr_ != other.ptr_; }

void BTHomePayloadDecoder::Iterator::stop_() {
  this->ptr_ = nullptr;
  this->remaining_ = 0;
}

void BTHomePayloadDecoder::Iterator::parse_next_() {
  if (this->remaining_ == 0) {
    this->stop_();
    return;
  }

  const auto obj_type = static_cast<BTHomeObjectType>(*this->ptr_++);
  this->remaining_--;

  size_t value_length;
  switch (obj_type) {
    case BTHomeObjectType::BTHOME_OBJECT_TYPE_TEXT:
    case BTHomeObjectType::BTHOME_OBJECT_TYPE_RAW:
      // A length byte, then the value. A length of 0 is a valid empty value.
      if (this->remaining_ == 0) {
        this->stop_();
        return;
      }
      value_length = *this->ptr_++;
      this->remaining_--;
      break;
    case BTHomeObjectType::BTHOME_OBJECT_TYPE_COMMAND:
      // The value keeps its length byte and opcode, followed by the arguments.
      if (this->remaining_ == 0) {
        this->stop_();
        return;
      }
      value_length = BTHOME_COMMAND_HEADER_SIZE + (*this->ptr_ & BTHOME_COMMAND_ARG_LENGTH_MASK);
      break;
    default:
      value_length = get_bthome_value_length(obj_type);
      if (value_length == 0) {
        // Unknown type: its length is unknown, so nothing after it can be read.
        this->stop_();
        return;
      }
      break;
  }

  if (this->remaining_ < value_length) {
    this->stop_();
    return;
  }

  if (obj_type < this->current_obj_.type) {
    ESP_LOGVV(TAG, "BTHome objects not in ascending order");
  }

  this->current_obj_ = {obj_type, this->ptr_, value_length};
  this->ptr_ += value_length;
  this->remaining_ -= value_length;
}

BTHomePayloadDecoder::BTHomePayloadDecoder(const uint8_t *payload, size_t size) : payload_(payload), size_(size) {}

BTHomePayloadDecoder::Iterator BTHomePayloadDecoder::begin() const { return Iterator(this->payload_, this->size_); }
BTHomePayloadDecoder::Iterator BTHomePayloadDecoder::end() const { return Iterator(nullptr, 0); }

}  // namespace esphome::bthome
