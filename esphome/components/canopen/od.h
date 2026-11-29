#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <type_traits>

#include "od_handler.h"  // CANopenNode's CANopen.h, after esphome/core/defines.h

namespace esphome::canopen {

// Attributes of OD entries (CANopenNode's ODA_* values)
constexpr uint8_t OD_READ = ODA_SDO_R;
constexpr uint8_t OD_WRITE = ODA_SDO_W;
constexpr uint8_t OD_READ_WRITE = ODA_SDO_RW;
// mappable to a TPDO / RPDO
constexpr uint8_t OD_TPDO = ODA_TPDO;
constexpr uint8_t OD_RPDO = ODA_RPDO;

// An ObjectDictionary's storage, one per hub, sized by codegen (canopen.request_od()): the entries (plus a blank one,
// OD_find()'s end marker), vars, arrays, record subs, handlers and the entry each handler is for, back to back.
template<uint16_t VARS, uint16_t ARRAYS, uint16_t RECORDS, uint16_t RECORD_SUBS, uint16_t HANDLERS> struct OdTable {
  static constexpr size_t BYTES = (VARS + ARRAYS + RECORDS + 1) * sizeof(OD_entry_t) + VARS * sizeof(OD_obj_var_t) +
                                  ARRAYS * sizeof(OD_obj_array_t) + RECORD_SUBS * sizeof(OD_obj_record_t) +
                                  HANDLERS * (sizeof(OD_extension_t) + sizeof(uint16_t));
  alignas(OD_entry_t) uint8_t storage[BYTES]{};
};
// every part starts aligned: all but the uint16_t handler indexes (last) have the entries' alignment
static_assert(alignof(OD_obj_var_t) == alignof(OD_entry_t) && alignof(OD_obj_array_t) == alignof(OD_entry_t) &&
              alignof(OD_obj_record_t) == alignof(OD_entry_t) && alignof(OD_extension_t) == alignof(OD_entry_t));

// Object dictionary built at setup (CO_MULTIPLE_OD) in the OdTable from set_table(). The caller owns the value storage.
class ObjectDictionary {
 public:
  struct RecordSub {
    uint8_t sub;
    OD_attr_t attr;
    void *data;
    OD_size_t len;
  };

  // from codegen, before any add
  template<uint16_t VARS, uint16_t ARRAYS, uint16_t RECORDS, uint16_t RECORD_SUBS, uint16_t HANDLERS>
  void set_table(OdTable<VARS, ARRAYS, RECORDS, RECORD_SUBS, HANDLERS> *table) {
    this->table_ = table->storage;
    this->vars_cap_ = VARS;
    this->arrays_cap_ = ARRAYS;
    this->records_cap_ = RECORDS;
    this->record_subs_cap_ = RECORD_SUBS;
    this->extensions_cap_ = HANDLERS;
  }

  void add_var(uint16_t index, OD_attr_t attr, void *data, OD_size_t len);
  // ARRAY: sub0 = *count (count_attr), subs 1..n = elements of elem_len bytes at data
  void add_array(uint16_t index, OD_attr_t attr, uint8_t *count, void *data, OD_size_t elem_len, uint8_t n,
                 OD_attr_t count_attr = ODA_SDO_R);
  // RECORD: subs are looked up by subindex, so sub0 (highest subindex, uint8_t) is passed like the others
  void add_record(uint16_t index, std::initializer_list<RecordSub> subs) {
    this->add_record(index, subs.begin(), subs.size());
  }
  void add_record(uint16_t index, const RecordSub *subs, size_t count);
  // read-only VISIBLE_STRING VAR. Without ODA_STR the SDO server indicates the exact size (short strings go
  // expedited). An empty string is one zero byte: CANopenNode aborts zero-length uploads.
  void add_string(uint16_t index, const char *str);

  // No adds after this. False on a full table, a duplicate index or a stray handler; every access is refused then.
  bool finalize();
  // used / declared per kind, one config line
  void dump_usage(const char *tag) const;
  bool finalized() const { return this->od_.list != nullptr; }

  // nullptr before finalize()
  OD_entry_t *find(uint16_t index) { return this->finalized() ? OD_find(&this->od_, index) : nullptr; }
  OD_t *od() { return &this->od_; }

  // --- Handlers (od_handler.cpp) ---
  // handler->od_read() / od_write() run for every access to the entry
  template<typename T> void set_object(uint16_t index, T *handler) {
    static_assert(std::is_base_of_v<OdObject, T>, "OD handlers derive from canopen::OdObject");
    this->set_extension_(index, OD_extension_t{handler, &read_trampoline<T>, &write_trampoline<T>, {}});
  }
  // Access through the handler, like an SDO transfer, after finalize(). A fixed-size entry takes exactly its size
  // (no ODA_STR handling).
  OdResult write(uint16_t index, uint8_t sub, const void *data, size_t len);
  // *len: bytes read. DATA_LONG past max_len; the handler's side effects still happen.
  OdResult read(uint16_t index, uint8_t sub, void *data, size_t max_len, size_t *len);
  // without running the handler; 0 for a domain, a missing entry or before finalize()
  size_t value_size(uint16_t index, uint8_t sub);

 protected:
  // logs an add after finalize()
  bool added_after_finalize_(uint16_t index);
  // adds needed to used; false past capacity, which fails finalize() (it logs the totals once)
  bool reserve_(uint16_t &used, uint16_t needed, uint16_t capacity);
  // kept sorted by index for OD_find(); a duplicate index is logged and fails finalize()
  void add_entry_(uint16_t index, uint8_t sub_count, uint8_t type, void *object);
  // the parts of the table (OdTable), from the caps
  OD_entry_t *entries_() const { return reinterpret_cast<OD_entry_t *>(this->table_); }
  OD_obj_var_t *vars_() const {
    return reinterpret_cast<OD_obj_var_t *>(this->entries_() + this->vars_cap_ + this->arrays_cap_ +
                                            this->records_cap_ + 1);
  }
  OD_obj_array_t *arrays_() const { return reinterpret_cast<OD_obj_array_t *>(this->vars_() + this->vars_cap_); }
  OD_obj_record_t *record_subs_() const {
    return reinterpret_cast<OD_obj_record_t *>(this->arrays_() + this->arrays_cap_);
  }
  OD_extension_t *extensions_() const {
    return reinterpret_cast<OD_extension_t *>(this->record_subs_() + this->record_subs_cap_);
  }
  uint16_t *extension_index_() const {
    return reinterpret_cast<uint16_t *>(this->extensions_() + this->extensions_cap_);
  }

  // --- Handlers (od_handler.cpp) ---
  void set_extension_(uint16_t index, const OD_extension_t &extension);
#ifdef USE_CANOPEN_OD_HANDLERS
  // links the sorted entries to their handlers; false for a missing entry or a second handler
  bool attach_handlers_();
#endif
  // the entry's sub for an access; DEVICE_STATE before finalize() or after a failed one
  OdResult get_sub_(uint16_t index, uint8_t sub, OD_IO_t *io);
  template<typename T>
  static ODR_t read_trampoline(OD_stream_t *stream, void *buf, OD_size_t count, OD_size_t *count_read) {
    size_t done = 0;
    auto ret = static_cast<T *>(stream->object)->od_read(OdStream(stream), buf, count, &done);
    *count_read = done;
    return static_cast<ODR_t>(ret);
  }
  template<typename T>
  static ODR_t write_trampoline(OD_stream_t *stream, const void *buf, OD_size_t count, OD_size_t *count_written) {
    size_t done = 0;
    auto ret = static_cast<T *>(stream->object)->od_write(OdStream(stream), buf, count, &done);
    *count_written = done;
    return static_cast<ODR_t>(ret);
  }

  // set_table()
  uint8_t *table_{nullptr};
  // size: the entries added so far; list: nullptr until finalize()
  OD_t od_{0, nullptr};
  uint16_t vars_cap_{0};
  uint16_t arrays_cap_{0};
  uint16_t records_cap_{0};
  uint16_t record_subs_cap_{0};
  uint16_t extensions_cap_{0};
  uint16_t vars_used_{0};
  uint16_t arrays_used_{0};
  uint16_t records_used_{0};
  uint16_t record_subs_used_{0};
  uint16_t extensions_used_{0};
  bool invalid_{false};  // an add without room, or finalize() failed
};

}  // namespace esphome::canopen
