#include "od.h"

#include <algorithm>
#include <cstring>

#include "esphome/core/log.h"

namespace esphome::canopen {

ESPHOME_LOG_TAG(TAG, "canopen.od");

static OD_attr_t multi_byte(OD_attr_t attr, OD_size_t len) { return len >= 2 ? attr | ODA_MB : attr; }

bool ObjectDictionary::added_after_finalize_(uint16_t index) {
  if (!this->finalized())
    return false;
  ESP_LOGE(TAG, "OD 0x%04x added after init, ignored", index);
  return true;
}

bool ObjectDictionary::reserve_(uint16_t &used, uint16_t needed, uint16_t capacity) {
  // counted also past the capacity, for finalize()'s report
  used += needed;
  if (used <= capacity)
    return true;
  this->invalid_ = true;
  return false;
}

void ObjectDictionary::add_var(uint16_t index, OD_attr_t attr, void *data, OD_size_t len) {
  const uint16_t slot = this->vars_used_;
  if (this->added_after_finalize_(index) || !this->reserve_(this->vars_used_, 1, this->vars_cap_))
    return;
  OD_obj_var_t *var = &this->vars_()[slot];
  *var = OD_obj_var_t{data, multi_byte(attr, len), len};
  this->add_entry_(index, 1, ODT_VAR, var);
}

void ObjectDictionary::add_array(uint16_t index, OD_attr_t attr, uint8_t *count, void *data, OD_size_t elem_len,
                                 uint8_t n, OD_attr_t count_attr) {
  const uint16_t slot = this->arrays_used_;
  if (this->added_after_finalize_(index) || !this->reserve_(this->arrays_used_, 1, this->arrays_cap_))
    return;
  OD_obj_array_t *array = &this->arrays_()[slot];
  *array = OD_obj_array_t{count, data, count_attr, multi_byte(attr, elem_len), elem_len, elem_len};
  this->add_entry_(index, static_cast<uint8_t>(n + 1), ODT_ARR, array);
}

void ObjectDictionary::add_record(uint16_t index, const RecordSub *subs, size_t count) {
  const uint16_t first = this->record_subs_used_;
  if (this->added_after_finalize_(index))
    return;
  const bool room = this->reserve_(this->records_used_, 1, this->records_cap_);
  if (!this->reserve_(this->record_subs_used_, count, this->record_subs_cap_) || !room)
    return;
  OD_obj_record_t *record = &this->record_subs_()[first];
  for (size_t i = 0; i < count; i++) {
    const RecordSub &s = subs[i];
    record[i] = OD_obj_record_t{s.data, s.sub, multi_byte(s.attr, s.len), s.len};
  }
  this->add_entry_(index, static_cast<uint8_t>(count), ODT_REC, record);
}

void ObjectDictionary::add_string(uint16_t index, const char *str) {
  const uint16_t slot = this->vars_used_;
  if (this->added_after_finalize_(index) || !this->reserve_(this->vars_used_, 1, this->vars_cap_))
    return;
  OD_size_t len = std::strlen(str);
  OD_obj_var_t *var = &this->vars_()[slot];
  // no ODA_MB: a string has no byte order
  *var = OD_obj_var_t{const_cast<char *>(str), ODA_SDO_R, len > 0 ? len : 1};
  this->add_entry_(index, 1, ODT_VAR, var);
}

void ObjectDictionary::add_entry_(uint16_t index, uint8_t sub_count, uint8_t type, void *object) {
  OD_entry_t *entries = this->entries_();
  OD_entry_t *end = entries + this->od_.size;
  // setup only, small tables: shift the tail
  OD_entry_t *pos = end;
  while (pos != entries && (pos - 1)->index > index)
    pos--;
  if (pos != entries && (pos - 1)->index == index) {
    ESP_LOGE(TAG, "OD 0x%04x added twice", index);
    this->invalid_ = true;
    return;
  }
  std::move_backward(pos, end, end + 1);
  *pos = OD_entry_t{index, sub_count, type, object, nullptr};
  this->od_.size++;
}

bool ObjectDictionary::finalize() {
  // entries_()[od_.size] stays blank: OD_find()'s end marker
  this->od_.list = this->entries_();
  if (this->vars_used_ > this->vars_cap_ || this->arrays_used_ > this->arrays_cap_ ||
      this->records_used_ > this->records_cap_ || this->record_subs_used_ > this->record_subs_cap_ ||
      this->extensions_used_ > this->extensions_cap_) {
    ESP_LOGE(TAG,
             "OD table full: vars %u/%u, arrays %u/%u, records %u/%u, subs %u/%u, handlers %u/%u (used/declared); a "
             "component adds more than it declared with canopen.request_od()",
             this->vars_used_, this->vars_cap_, this->arrays_used_, this->arrays_cap_, this->records_used_,
             this->records_cap_, this->record_subs_used_, this->record_subs_cap_, this->extensions_used_,
             this->extensions_cap_);
  }
  bool ok = !this->invalid_;
#ifdef USE_CANOPEN_OD_HANDLERS
  // a full table may hold fewer handlers than were counted: attach only a complete one
  if (ok && !this->attach_handlers_())
    ok = false;
#endif
  this->invalid_ = !ok;
  return ok;
}

void ObjectDictionary::dump_usage(const char *tag) const {
  ESP_LOGCONFIG(tag, "  OD: vars %u/%u, arrays %u/%u, records %u/%u, subs %u/%u, handlers %u/%u", this->vars_used_,
                this->vars_cap_, this->arrays_used_, this->arrays_cap_, this->records_used_, this->records_cap_,
                this->record_subs_used_, this->record_subs_cap_, this->extensions_used_, this->extensions_cap_);
}

}  // namespace esphome::canopen
