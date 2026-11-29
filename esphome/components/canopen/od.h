#pragma once

#include <array>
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

// The storage of an ObjectDictionary, sized at compile time: codegen emits one per hub, from what the hub itself adds
// and what components declare with canopen.request_od(). Records take one entry each and their subs from
// RECORD_SUBS; strings are VARS. The last entry stays blank (OD_find()'s end marker).
template<uint16_t VARS, uint16_t ARRAYS, uint16_t RECORDS, uint16_t RECORD_SUBS, uint16_t HANDLERS> struct OdTable {
  std::array<OD_entry_t, VARS + ARRAYS + RECORDS + 1> entries{};
  std::array<OD_obj_var_t, VARS> vars{};
  std::array<OD_obj_array_t, ARRAYS> arrays{};
  std::array<OD_obj_record_t, RECORD_SUBS> record_subs{};
  std::array<OD_extension_t, HANDLERS> extensions{};
  std::array<uint16_t, HANDLERS> extension_index{};  // the entry each handler is for, until finalize()
};

// Object dictionary built at runtime (CO_MULTIPLE_OD). add_*() write the entries into the OdTable codegen hands over
// (set_table()), and finalize() sorts them into CANopenNode's OD_entry_t list. More entries than the table holds are
// logged, and finalize() fails. The value storage is owned by the caller and must outlive the OD.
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
    this->entries_ = table->entries.data();
    this->vars_ = table->vars.data();
    this->arrays_ = table->arrays.data();
    this->record_subs_ = table->record_subs.data();
    this->extensions_ = table->extensions.data();
    this->extension_index_ = table->extension_index.data();
    this->entries_cap_ = VARS + ARRAYS + RECORDS;
    this->vars_cap_ = VARS;
    this->arrays_cap_ = ARRAYS;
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

  // No adds after this. False for an entry or handler the table had no room for, a duplicate index, a handler without
  // an entry or a second handler; every access is refused then.
  bool finalize();
  bool finalized() const { return this->od_.list != nullptr; }

  // nullptr before finalize() (od_.size counts the entries added so far)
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
  // before finalize() and with room for one more entry (entries = 0: a handler) and needed more objects of a kind
  // (used of capacity); logs and fails finalize() otherwise
  bool has_room_(uint16_t index, uint16_t entries, uint16_t used, uint16_t needed, uint16_t capacity);
  void add_entry_(uint16_t index, uint8_t sub_count, uint8_t type, void *object) {
    this->entries_[this->od_.size++] = OD_entry_t{index, sub_count, type, object, nullptr};
  }

  // --- Handlers (od_handler.cpp) ---
  void set_extension_(uint16_t index, const OD_extension_t &extension);
  // links the sorted entries to their handlers; false for a missing entry or a second handler
  bool attach_handlers_();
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

  // set_table(); entries_cap_ excludes the blank last entry
  OD_entry_t *entries_{nullptr};
  OD_obj_var_t *vars_{nullptr};
  OD_obj_array_t *arrays_{nullptr};
  OD_obj_record_t *record_subs_{nullptr};
  OD_extension_t *extensions_{nullptr};
  uint16_t *extension_index_{nullptr};
  // size: the entries added so far; list: nullptr until finalize()
  OD_t od_{0, nullptr};
  uint16_t entries_cap_{0};
  uint16_t vars_cap_{0};
  uint16_t arrays_cap_{0};
  uint16_t record_subs_cap_{0};
  uint16_t extensions_cap_{0};
  uint16_t vars_used_{0};
  uint16_t arrays_used_{0};
  uint16_t record_subs_used_{0};
  uint16_t extensions_used_{0};
  bool invalid_{false};  // an add without room, or finalize() failed
};

}  // namespace esphome::canopen
