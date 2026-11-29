#include "od.h"

#include <algorithm>
#include <cstring>

#include "esphome/core/log.h"

namespace esphome::canopen {

ESPHOME_LOG_TAG(TAG, "canopen.od");

static OD_attr_t multi_byte(OD_attr_t attr, OD_size_t len) { return len >= 2 ? attr | ODA_MB : attr; }

bool ObjectDictionary::has_room_(uint16_t index, uint16_t entries, uint16_t used, uint16_t needed, uint16_t capacity) {
  if (this->finalized()) {
    ESP_LOGE(TAG, "OD 0x%04x added after init, ignored", index);
    return false;
  }
  if (this->entries_cap_ - this->od_.size < entries || capacity - used < needed) {
    ESP_LOGE(TAG, "OD 0x%04x: no room in the table, its counts aren't declared (canopen.request_od())", index);
    this->invalid_ = true;
    return false;
  }
  return true;
}

void ObjectDictionary::add_var(uint16_t index, OD_attr_t attr, void *data, OD_size_t len) {
  if (!this->has_room_(index, 1, this->vars_used_, 1, this->vars_cap_))
    return;
  OD_obj_var_t *var = &this->vars_[this->vars_used_++];
  *var = OD_obj_var_t{data, multi_byte(attr, len), len};
  this->add_entry_(index, 1, ODT_VAR, var);
}

void ObjectDictionary::add_array(uint16_t index, OD_attr_t attr, uint8_t *count, void *data, OD_size_t elem_len,
                                 uint8_t n, OD_attr_t count_attr) {
  if (!this->has_room_(index, 1, this->arrays_used_, 1, this->arrays_cap_))
    return;
  OD_obj_array_t *array = &this->arrays_[this->arrays_used_++];
  *array = OD_obj_array_t{count, data, count_attr, multi_byte(attr, elem_len), elem_len, elem_len};
  this->add_entry_(index, static_cast<uint8_t>(n + 1), ODT_ARR, array);
}

void ObjectDictionary::add_record(uint16_t index, const RecordSub *subs, size_t count) {
  if (!this->has_room_(index, 1, this->record_subs_used_, count, this->record_subs_cap_))
    return;
  OD_obj_record_t *record = &this->record_subs_[this->record_subs_used_];
  for (size_t i = 0; i < count; i++) {
    const RecordSub &s = subs[i];
    record[i] = OD_obj_record_t{s.data, s.sub, multi_byte(s.attr, s.len), s.len};
  }
  this->record_subs_used_ += count;
  this->add_entry_(index, static_cast<uint8_t>(count), ODT_REC, record);
}

void ObjectDictionary::add_string(uint16_t index, const char *str) {
  if (!this->has_room_(index, 1, this->vars_used_, 1, this->vars_cap_))
    return;
  OD_size_t len = std::strlen(str);
  OD_obj_var_t *var = &this->vars_[this->vars_used_++];
  // no ODA_MB: a string has no byte order
  *var = OD_obj_var_t{const_cast<char *>(str), ODA_SDO_R, len > 0 ? len : 1};
  this->add_entry_(index, 1, ODT_VAR, var);
}

bool ObjectDictionary::finalize() {
  bool ok = !this->invalid_;
  if (this->entries_ == nullptr) {
    // no table: an empty OD, still with the blank last element
    static OD_entry_t blank{};
    this->od_.list = &blank;
    this->invalid_ = !ok;
    return ok;
  }
  OD_entry_t *begin = this->entries_;
  OD_entry_t *end = begin + this->od_.size;
  std::sort(begin, end, [](const OD_entry_t &a, const OD_entry_t &b) { return a.index < b.index; });
  for (OD_entry_t *e = begin + 1; e < end; e++) {
    if (e->index == (e - 1)->index) {
      ESP_LOGE(TAG, "OD 0x%04x added twice", e->index);
      ok = false;
    }
  }
  if (!this->attach_handlers_())
    ok = false;
  // entries_[od_.size] is the blank last element: set_table() leaves it out of entries_cap_
  this->od_.list = begin;
  this->invalid_ = !ok;
  return ok;
}

}  // namespace esphome::canopen
