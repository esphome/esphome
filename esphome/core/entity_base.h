#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include "defines.h"
#include "string_ref.h"
#include "helpers.h"
#include "log.h"
#include "hal.h"
#include "preferences.h"

#ifdef USE_DEVICES
#include "device.h"
#endif

// Forward declarations for friend access from codegen-generated setup()
void setup();           // NOLINT(readability-redundant-declaration) - may be declared in Arduino.h
void original_setup();  // NOLINT(readability-redundant-declaration) - used by cpp unit tests

namespace esphome {

// MQTT registers on every exposed entity, so the list is held inline instead of allocated on first add.
#ifdef USE_MQTT
template<typename Sig> using EntityCallbackManager = CallbackManager<Sig>;
#else
template<typename Sig> using EntityCallbackManager = LazyCallbackManager<Sig>;
#endif

// Extern lookup functions for entity string tables.
// Generated code provides strong definitions; weak defaults return "".
extern const char *entity_device_class_lookup(uint8_t index);
extern const char *entity_uom_lookup(uint8_t index);
extern const char *entity_icon_lookup(uint8_t index);

// Maximum device name length - keep in sync with validate_hostname() in esphome/core/config.py
static constexpr size_t ESPHOME_DEVICE_NAME_MAX_LEN = 31;

// Maximum friendly name length for entities and sub-devices - keep in sync with FRIENDLY_NAME_MAX_LEN in
// esphome/core/config.py
static constexpr size_t ESPHOME_FRIENDLY_NAME_MAX_LEN = 120;

// Maximum entity name length - keep in sync with NAME_MAX_LENGTH in esphome/config_validation.py
static constexpr size_t ESPHOME_ENTITY_NAME_MAX_LEN = 120;

static constexpr size_t ENTITY_NAME_BUF_SIZE = ESPHOME_ENTITY_NAME_MAX_LEN + 1;

// Maximum domain length (longest: "alarm_control_panel" = 19)
static constexpr size_t ESPHOME_DOMAIN_MAX_LEN = 20;

// Maximum size for object_id buffer (friendly_name + null + margin)
static constexpr size_t OBJECT_ID_MAX_LEN = 128;

// Maximum state length that Home Assistant will accept without raising ValueError
static constexpr size_t MAX_STATE_LEN = 255;

// Maximum device class string buffer size (47 chars + null terminator)
// Longest standard device class: "volatile_organic_compounds_parts" (32 chars)
// Device classes are stored in PROGMEM; on ESP8266 they must be copied to a stack buffer.
static constexpr size_t MAX_DEVICE_CLASS_LENGTH = 48;

// Maximum icon string buffer size (63 chars + null terminator)
// Icons are stored in PROGMEM; on ESP8266 they must be copied to a stack buffer.
static constexpr size_t MAX_ICON_LENGTH = 64;

enum EntityCategory : uint8_t {
  ENTITY_CATEGORY_NONE = 0,
  ENTITY_CATEGORY_CONFIG = 1,
  ENTITY_CATEGORY_DIAGNOSTIC = 2,
};

// Bit layout of EntityInfo::fields.
// Keep in sync with _*_SHIFT constants in esphome/core/entity_helpers.py
static constexpr uint8_t ENTITY_FIELD_DC_SHIFT = 0;
static constexpr uint8_t ENTITY_FIELD_UOM_SHIFT = 8;
static constexpr uint8_t ENTITY_FIELD_ICON_SHIFT = 16;
static constexpr uint8_t ENTITY_FIELD_INTERNAL_SHIFT = 24;
static constexpr uint8_t ENTITY_FIELD_DISABLED_BY_DEFAULT_SHIFT = 25;
static constexpr uint8_t ENTITY_FIELD_ENTITY_CATEGORY_SHIFT = 26;
// The name is that of the device or the friendly name
static constexpr uint8_t ENTITY_FIELD_FALLBACK_NAME_SHIFT = 28;

/// Constant properties of an entity, kept in flash. 32-bit members only: ESP8266 reads flash in whole words.
struct EntityInfo {
  ProgmemStringRef name;
  uint32_t key;
  uint32_t fields;  // ENTITY_FIELD_*_SHIFT
#ifdef USE_DEVICES
  Device *device;
#endif
};

#ifdef ESPHOME_ENTITY_INFO_COUNT
/// Constant records, by the index setup() passes
extern const std::array<EntityInfo, ESPHOME_ENTITY_INFO_COUNT> ENTITY_INFOS;
#endif

/// For entities that were never configured
extern const EntityInfo EMPTY_ENTITY_INFO;

// The generic Entity base class that provides an interface common to all Entities.
class EntityBase {
 public:
#ifdef USE_ESP8266
  /// The name is in flash here; the first call makes a RAM copy that is kept for the life of the device.
  // Remove before 2027.5.0
  ESPDEPRECATED("Use get_name_to() or get_log_name() instead. Will be removed in ESPHome 2027.5.0", "2026.11.0")
  const StringRef &get_name() const;
  /// Get the name of this Entity, copied out of flash into buffer.
  StringRef get_name_to(std::span<char, ENTITY_NAME_BUF_SIZE> buffer) const {
    return StringRef(buffer.data(), this->write_name_to(buffer.data(), buffer.size()));
  }
#else
  // Remove before 2027.5.0
  ESPDEPRECATED("Use get_name_to() or get_log_name() instead. Will be removed in ESPHome 2027.5.0", "2026.11.0")
  const StringRef &get_name() const { return this->info_->name.ram_ref(); }
  const StringRef &get_name_to(std::span<char, ENTITY_NAME_BUF_SIZE> /*buffer*/) const {
    return this->info_->name.ram_ref();
  }
#endif

  bool name_equals(const StringRef &other) const { return this->info_->name.equals(other); }

  /// The name as stored, for consumers that read flash themselves (e.g. API progmem fields).
  progmem_ref_t<ProgmemStringRef> get_name_progmem() const { return progmem_load(&this->info_->name); }

  /// Copy the name into buf (null terminated), returns its length.
  size_t write_name_to(char *buf, size_t buf_size) const { return this->info_->name.write_to(buf, buf_size); }

  /// Get the name for a "%s" log argument (LOG_STR_ARG).
  const LogString *get_log_name() const { return reinterpret_cast<const LogString *>(this->info_->name.progmem_ptr()); }

  // Get whether this Entity has its own name or it should use the device friendly_name.
  bool has_own_name() const { return this->field_<ENTITY_FIELD_FALLBACK_NAME_SHIFT, 1>() == 0; }

  /// The key sent to API clients and used to route entity state: FNV-1 hash of the raw entity name.
  uint32_t get_entity_key() const { return progmem_load(&this->info_->key); }

  /// Returns the LEGACY sanitized-object_id hash, unchanged from previous releases, so existing
  /// callers keep stable values (for example preference keys). It is no longer the API key.
  // Remove before 2027.6.0
  ESPDEPRECATED("Returns the old sanitized object_id hash, which is no longer the key sent to API clients. Use "
                "get_entity_key() for the entity key, or make_entity_preference<T>() for preference storage. "
                "Will be removed in 2027.6.0.",
                "2026.12.0")
  uint32_t get_object_id_hash() const { return this->calc_old_object_id_hash_(); }

  /// Get object_id with zero heap allocation
  /// For static case: returns StringRef to internal storage (buffer unused)
  /// For dynamic case: formats into buffer and returns StringRef to buffer
  StringRef get_object_id_to(std::span<char, OBJECT_ID_MAX_LEN> buf) const;

  /// Write object_id directly to buffer, returns length written (excluding null)
  /// Useful for building compound strings without intermediate buffer
  size_t write_object_id_to(char *buf, size_t buf_size) const;

  // Get whether this Entity should be hidden outside ESPHome
  bool is_internal() const { return this->flags_.internal; }

  // Set whether this Entity should be hidden outside ESPHome. Prefer the 'internal:' YAML key
  // whenever possible: it is guaranteed and has none of the limitations below. Use this only when
  // the decision can only be made at boot. Must be called before MQTT and the API read the flag:
  // from on_boot at the default priority, or a setup() that runs above setup_priority::AFTER_WIFI.
  // If the answer comes from a device handshake, hold setup with can_proceed() until it arrives.
  // Calls after setup finishes are undefined behavior: the flag is still written and an error is
  // logged, and from 2027.3.0 the call will be ignored.
  //
  // Known limitations. Not bugs, so no issue reports please; a PR that removes one with no RAM
  // or performance cost would be considered.
  // - No consumer is notified of a change, so the flag can only be decided once per boot.
  // - The guard is coarse: a call from a priority below AFTER_WIFI (an on_boot with a low priority,
  //   or a setup() at LATE) still passes, but the API camera listener is already registered, MQTT
  //   (AFTER_CONNECTION) has cached the flag, and an API client that connected while setup was
  //   stalled on a slow component has already listed the entities, so they keep the old value.
  // - Un-hiding an entity declared 'internal: true' in YAML skips the duplicate name check that
  //   codegen runs for exposed entities, so a name collision can surface at runtime. Entities with
  //   only an 'id:' are forced internal and use the id as their name.
  // - Zigbee codegen skips YAML internal entities entirely, so un-hiding cannot add them to Zigbee.
  void set_internal(bool internal);

  // Check if this object is declared to be disabled by default.
  // That means that when the device gets added to Home Assistant (or other clients) it should
  // not be added to the default view by default, and a user action is necessary to manually add it.
  bool is_disabled_by_default() const { return this->field_<ENTITY_FIELD_DISABLED_BY_DEFAULT_SHIFT, 1>() != 0; }

  // Get the entity category.
  EntityCategory get_entity_category() const {
    return static_cast<EntityCategory>(this->field_<ENTITY_FIELD_ENTITY_CATEGORY_SHIFT, 3>());
  }

  // Get this entity's device class into a stack buffer.
  // On non-ESP8266: returns pointer to PROGMEM string directly (buffer unused).
  // On ESP8266: copies from PROGMEM to buffer, returns buffer pointer.
  const char *get_device_class_to(std::span<char, MAX_DEVICE_CLASS_LENGTH> buffer) const;
  /// The device class as stored (in flash on ESP8266), for consumers that read flash themselves.
  ProgmemStringRef get_device_class_progmem() const;

  // Get unit of measurement as StringRef (from packed index)
  StringRef get_unit_of_measurement_ref() const;

  // Get this entity's icon into a stack buffer.
  // On ESP32: returns pointer to PROGMEM string directly (buffer unused).
  // On ESP8266: copies from PROGMEM to buffer, returns buffer pointer.
  const char *get_icon_to(std::span<char, MAX_ICON_LENGTH> buffer) const;
  /// The icon as stored (in flash on ESP8266), for consumers that read flash themselves.
  ProgmemStringRef get_icon_progmem() const;

#ifdef USE_DEVICES
  // Get this entity's device id
  uint32_t ESPHOME_ALWAYS_INLINE get_device_id() const {
    Device *device = this->info_->device;
    return device == nullptr ? 0 : device->get_device_id();
  }
  // Get the device this entity belongs to (nullptr if main device)
  Device *get_device() const { return this->info_->device; }
#endif

  // Check if this entity has state
  bool has_state() const { return this->flags_.has_state; }

  // Set has_state - for components that need to manually set this
  void set_has_state(bool state) { this->flags_.has_state = state; }

  /// Get the LEGACY preference key: FNV-1 hash of the sanitized object_id, XOR device_id.
  /// Keeps the old algorithm so external callers that store preferences under it keep stable keys;
  /// make_entity_preference() migrates to the raw-name key, this method never will.
  ESPDEPRECATED("Use make_entity_preference<T>() instead, or preferences won't be migrated. "
                "See https://github.com/esphome/backlog/issues/85. Will be removed in 2027.1.0.",
                "2026.7.0")
  uint32_t get_preference_hash() { return this->old_preference_key_base_(); }

  /// Create a preference object for storing this entity's state/settings.
  /// @tparam T The type of data to store (must be trivially copyable)
  /// @param version Optional version hash XORed with preference key (change when struct layout changes)
  template<typename T> ESPPreferenceObject make_entity_preference(uint32_t version = 0) {
    static_assert(std::is_trivially_copyable<T>::value, "T must be trivially copyable");
    return this->make_entity_preference_(sizeof(T), version);
  }

  /// As make_entity_preference(), stored in flash or RTC memory where the backend supports the choice.
  template<typename T> ESPPreferenceObject make_entity_preference(uint32_t version, bool in_flash) {
    static_assert(std::is_trivially_copyable<T>::value, "T must be trivially copyable");
    return this->make_entity_preference_(sizeof(T), version, in_flash);
  }

 protected:
  friend void ::setup();
  friend void ::original_setup();
  friend class Application;

  /// Replaces everything set before, the device included; info must outlive the entity.
  void set_entity_info_(const EntityInfo *info) {
    this->info_ = info;
    this->flags_.info_in_ram = false;
    this->flags_.internal = this->field_<ENTITY_FIELD_INTERNAL_SHIFT, 1>();
  }

  /// Codegen only, not an API: takes the index in ENTITY_INFOS, which costs less flash in setup() than an address.
  void use_entity_info_(uint32_t index);

  /// Codegen only, not an API: adds the name and key to a record in RAM; with a MAC suffix they are known at boot.
  void set_fallback_info_(EntityInfo *info);

  /// Codegen only, not an API: sets up an entity in RAM when the address of its device is not known at build time.
  void configure_entity_(const char *name, uint32_t entity_key, uint32_t entity_fields);

#ifdef USE_DEVICES
  /// Codegen only, not an API. Call before configure_entity_(), which may use the name of the device.
  void set_device_(Device *device) { this->ram_info_()->device = device; }
#endif

  /// Non-template helpers for make_entity_preference() to avoid code bloat.
  ESPPreferenceObject make_entity_preference_(size_t size, uint32_t version);
  ESPPreferenceObject make_entity_preference_(size_t size, uint32_t version, bool in_flash);
  uint32_t entity_preference_key_(uint32_t version) const { return this->preference_key_base_() ^ version; }
  /// Moves data stored under the legacy key to pref's raw-name key once; a no-op on slot-based backends.
  /// See: https://github.com/esphome/backlog/issues/85
  void migrate_entity_preference_(ESPPreferenceObject &pref, size_t size, uint32_t version) const;

  /// Reconstruct the LEGACY sanitized-object_id hash.
  uint32_t calc_old_object_id_hash_() const;

  uint32_t device_id_or_zero_() const {
#ifdef USE_DEVICES
    return this->get_device_id();
#else
    return 0;
#endif
  }
  /// Preference key base XOR device_id: the raw-name entity key on key-lookup backends. Slot-based backends
  /// keep the legacy key: it only tags a positional slot, so collisions cannot corrupt data there.
  /// See: https://github.com/esphome/backlog/issues/85
  uint32_t preference_key_base_() const {
#ifdef USE_PREFERENCE_KEY_LOOKUP
    return this->get_entity_key() ^ this->device_id_or_zero_();
#else
    return this->old_preference_key_base_();
#endif
  }
  /// Legacy preference key base: sanitized-object_id hash XOR device_id (0 for the main device).
  uint32_t old_preference_key_base_() const { return this->calc_old_object_id_hash_() ^ this->device_id_or_zero_(); }

  template<uint8_t SHIFT, uint32_t MASK> uint32_t field_() const {
    return (progmem_load(&this->info_->fields) >> SHIFT) & MASK;
  }

  /// Keeps the deprecated this->name_.c_str() working; the empty first member has the address of its entity.
  // Remove before 2027.5.0
  struct DeprecatedName {
    ESPDEPRECATED("Use get_log_name() or get_name_to() instead. Will be removed in ESPHome 2027.5.0", "2026.11.0")
    const char *c_str() const { return reinterpret_cast<const EntityBase *>(this)->info_->name.progmem_ptr(); }
  };
  [[no_unique_address]] DeprecatedName name_;

 private:
  EntityInfo *ram_info_();

  // Only writable when flags_.info_in_ram is set
  const EntityInfo *info_{&EMPTY_ENTITY_INFO};

 protected:
  struct EntityFlags {
    uint8_t internal : 1;
    uint8_t has_state : 1;
    uint8_t info_in_ram : 1;
    uint8_t reserved : 5;
  } flags_{};
};

/// Log "<prefix><type> '<name>'" for a dump_config header; returns false when obj is null.
bool log_entity_header(const char *tag, const char *prefix, const char *type, const EntityBase *obj);

/// Log entity icon if set (for use in dump_config)
#ifdef USE_ENTITY_ICON
#define LOG_ENTITY_ICON(tag, prefix, obj) log_entity_icon(tag, prefix, obj)
void log_entity_icon(const char *tag, const char *prefix, const EntityBase &obj);
#else
#define LOG_ENTITY_ICON(tag, prefix, obj) ((void) 0)
inline void log_entity_icon(const char *, const char *, const EntityBase &) {}
#endif
/// Log entity device class if set (for use in dump_config)
#define LOG_ENTITY_DEVICE_CLASS(tag, prefix, obj) log_entity_device_class(tag, prefix, obj)
void log_entity_device_class(const char *tag, const char *prefix, const EntityBase &obj);
/// Log entity unit of measurement if set (for use in dump_config)
#define LOG_ENTITY_UNIT_OF_MEASUREMENT(tag, prefix, obj) log_entity_unit_of_measurement(tag, prefix, obj)
void log_entity_unit_of_measurement(const char *tag, const char *prefix, const EntityBase &obj);

/// Call `entity->publish_state(...)` when `entity` is not null. `entity` is evaluated once and the
/// arguments only when it is set.
#define PUBLISH_STATE(entity, ...) \
  do { \
    auto *const esphome_publish_state_entity_ = (entity); \
    if (esphome_publish_state_entity_ != nullptr) \
      esphome_publish_state_entity_->publish_state(__VA_ARGS__); \
  } while (0)

/// Publish `value` to `entity` when the entity is configured and the value is set.
template<typename E, typename V> inline void publish_optional(E *entity, const optional<V> &value) {
  if (entity != nullptr && value.has_value())
    entity->publish_state(*value);
}

/** Base class for entities that track a typed state value with change-detection and callbacks.
 *
 * This class does not store the state value — subclasses own their storage. Whether a state
 * has been set is tracked by EntityBase::has_state().
 *
 * Subclasses must implement:
 *   - get_state(): return a const reference to the current value
 *   - set_state_value(): store a new value (called only when the state actually changes)
 *   - get_trigger_on_initial_state(): return whether callbacks should fire on the first state
 *
 * Subclasses may override set_new_state() to add behavior (logging, notifications) after calling
 * the base implementation. Since set_new_state() is virtual, callers like invalidate_state()
 * dispatch through the vtable to the subclass override in the .cpp, avoiding template code
 * bloat at inline call sites. Subclasses may also add a fast-path dedup check before calling
 * set_new_state() to skip virtual dispatch entirely when the state hasn't changed.
 *
 * Callback behavior:
 *   - full_state_callbacks_: fired on every change, receives optional<T> previous and current
 *   - state_callbacks_: fired only when the new state has a value, and either this is not the
 *     first state (had_state) or trigger_on_initial_state is set
 *
 * @tparam T The type of the state value
 * @tparam Base EntityBase, or a class derived from it whose small members go before the callbacks, in the padding at
 *              the end of EntityBase
 */
template<typename T, typename Base = EntityBase> class StatefulEntityBase : public Base {
  // set_new_state() copies old_state on every change and keeps a constexpr empty optional<T>; both need a trivial T
  static_assert(std::is_trivially_copyable_v<T>, "StatefulEntityBase requires a trivially copyable T");

 public:
  /// Return the current state value. Only valid when has_state() is true.
  virtual const T &get_state() const = 0;
  /// Return the current state if available, otherwise return the provided default.
  T get_state_default(T default_value) const { return this->has_state() ? this->get_state() : default_value; }
  /// Clear the state — sets has_state() to false and fires callbacks with nullopt.
  void invalidate_state() { this->set_new_state({}); }

  template<typename F> void add_full_state_callback(F &&callback) {
    this->full_state_callbacks_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_state_callback(F &&callback) {
    this->state_callbacks_.add(std::forward<F>(callback));
  }

 protected:
  /// Subclasses return whether callbacks should fire on the very first state.
  virtual bool get_trigger_on_initial_state() const = 0;

  /** Apply a new state, de-duplicating and firing callbacks as needed.
   *
   * Pass nullopt to invalidate (clear) the state. Pass a value to set it.
   * Returns true if the state actually changed, false if it was the same.
   * Subclasses may override to add logging/notifications after calling the base.
   */
  virtual bool set_new_state(const optional<T> &new_state) {
    // Access flags_ directly to avoid function call overhead in this hot path
    bool had_state = this->flags_.has_state;
    // Use pointer to avoid requiring T to be default-constructible
    const T *current = had_state ? &this->get_state() : nullptr;
    if (new_state.has_value()) {
      if (current != nullptr && *current == new_state.value())
        return false;  // same value, no change
    } else if (!had_state) {
      return false;  // already invalidated, no change
    }
    // Capture old_state before set_state_value — current pointer aliases subclass storage
    bool has_full_cbs = !this->full_state_callbacks_.empty();
    // Copying an empty local optional trips GCC -Wmaybe-uninitialized, so an empty old state is copied from a constant
    static constexpr optional<T> NO_STATE{};
    const optional<T> old_state = has_full_cbs ? (current != nullptr ? optional<T>(*current) : NO_STATE) : NO_STATE;
    // Update storage before firing callbacks so callback code can inspect current state
    this->flags_.has_state = new_state.has_value();
    if (new_state.has_value()) {
      this->set_state_value(new_state.value());
    }
    if (has_full_cbs)
      this->full_state_callbacks_.call(old_state, new_state);
    // had_state first: on every change except the first, skips the virtual call
    if (new_state.has_value() && (had_state || this->get_trigger_on_initial_state()))
      this->state_callbacks_.call(new_state.value());
    return true;
  }
  /// Subclasses implement this to store the actual value into their own storage.
  virtual void set_state_value(const T &value) = 0;
  LazyCallbackManager<void(optional<T> previous, optional<T> current)> full_state_callbacks_;
  EntityCallbackManager<void(T)> state_callbacks_;
};
}  // namespace esphome
