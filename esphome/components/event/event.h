#pragma once

#include <algorithm>
#include <cstring>
#include <limits>
#include <string>

#include "esphome/core/component.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"
#include "esphome/core/string_ref.h"

namespace esphome::event {

/// A codegen table in flash, or a heap copy of a runtime list (see ConstVector).
using EventTypes = ConstVector<const char *, true>;

#define LOG_EVENT(prefix, type, obj) \
  if (log_entity_header(TAG, prefix, LOG_STR_LITERAL(type), (obj))) { \
    LOG_ENTITY_ICON(TAG, prefix, *(obj)); \
    LOG_ENTITY_DEVICE_CLASS(TAG, prefix, *(obj)); \
  }

class Event : public EntityBase {
 private:
  static constexpr uint16_t NO_EVENT = 0xFFFF;

  /// Index into types_ of the last triggered event type, reset when types_ changes. First, so it uses the padding at
  /// the end of EntityBase.
  uint16_t last_event_type_index_{NO_EVENT};

 public:
  /// Trigger an event; the type is matched against the configured types by string compare.
  void trigger(const char *event_type);
  void trigger(const std::string &event_type) { this->trigger(event_type.c_str()); }

  /// Codegen only: points at a table that outlives the event (see ConstVector::assign_static).
  void set_event_types_static(const char *const *event_types, size_t count) {
    this->types_.assign_static(event_types, count);
    this->last_event_type_index_ = NO_EVENT;
  }
  /// Runtime lists are copied; the strings must still outlive the event.
  void set_event_types(std::initializer_list<const char *> event_types) {
    this->set_event_types_copy_(event_types.begin(), event_types.size());
  }
  /// Copy the event types of another event, for components that wrap one.
  void set_event_types(const EventTypes &event_types) {
    this->set_event_types_copy_(event_types.data(), event_types.size());
  }
  void set_event_types(const FixedVector<const char *> &event_types) {
    this->set_event_types_copy_(event_types.begin(), event_types.size());
  }

  // Deleted overloads to catch incorrect std::string usage at compile time with clear error messages
  void set_event_types(std::initializer_list<std::string> event_types) = delete;
  void set_event_types(const FixedVector<std::string> &event_types) = delete;

  /// Return the event types supported by this event.
  const EventTypes &get_event_types() const { return this->types_; }

  /// Return the last triggered event type, or empty StringRef if no event triggered yet.
  StringRef get_last_event_type() const {
    return this->has_event() ? StringRef(this->types_[this->last_event_type_index_]) : StringRef();
  }

  /// Return event type by index, or nullptr if index is out of bounds.
  const char *get_event_type(uint8_t index) const {
    return index < this->types_.size() ? this->types_[index] : nullptr;
  }

  /// Return index of last triggered event type, or max uint8_t if no event triggered yet.
  uint8_t get_last_event_type_index() const {
    // Most events have <3 types, uint8_t is sufficient for all reasonable scenarios
    return std::min<uint16_t>(this->last_event_type_index_, std::numeric_limits<uint8_t>::max());
  }

  /// Check if an event has been triggered.
  bool has_event() const { return this->last_event_type_index_ != NO_EVENT; }

  template<typename F> void add_on_event_callback(F &&callback) {
    this->event_callback_.add(std::forward<F>(callback));
  }

 protected:
  void set_event_types_copy_(const char *const *event_types, size_t count);

  EntityCallbackManager<void(StringRef event_type)> event_callback_;
  EventTypes types_;
};

}  // namespace esphome::event
