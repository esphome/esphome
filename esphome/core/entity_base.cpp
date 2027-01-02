#include "esphome/core/entity_base.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#include "esphome/core/string_ref.h"

#include <new>

namespace esphome {

ESPHOME_LOG_TAG(TAG, "entity_base");

#ifdef USE_ESP8266
namespace {
// RAM copies made by the deprecated get_name(), only for entities whose name is asked for. Remove before 2027.5.0
struct NameCopy {
  NameCopy *next;
  const char *key;
  StringRef ref;
};
NameCopy *name_copies = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
const StringRef EMPTY_NAME;
}  // namespace

const StringRef &EntityBase::get_name() const {
  const char *key = this->info_->name.progmem_ptr();
  for (NameCopy *copy = name_copies; copy != nullptr; copy = copy->next) {
    if (copy->key == key)
      return copy->ref;
  }
  size_t len = this->info_->name.size();
  void *mem = malloc(sizeof(NameCopy) + len + 1);  // NOLINT(cppcoreguidelines-no-malloc)
  if (mem == nullptr)
    return EMPTY_NAME;
  char *buf = static_cast<char *>(mem) + sizeof(NameCopy);
  this->info_->name.write_to(buf, len + 1);
  name_copies = new (mem) NameCopy{name_copies, key, StringRef(buf, len)};
  return name_copies->ref;
}
#endif

namespace {
// Reads name byte i; the name is in flash on ESP8266, and progmem_read_byte() also reads the RAM fallback name
auto name_reader(const ProgmemStringRef &name) {
  const auto *p = reinterpret_cast<const uint8_t *>(name.progmem_ptr());
  return [p](size_t i) { return static_cast<char>(progmem_read_byte(p + i)); };
}
}  // namespace

const EntityInfo EMPTY_ENTITY_INFO PROGMEM{.fields = 1UL << ENTITY_FIELD_FALLBACK_NAME_SHIFT};

#ifdef ESPHOME_ENTITY_INFO_COUNT
void EntityBase::use_entity_info_(uint32_t index) { this->set_entity_info_(&ENTITY_INFOS[index]); }
#endif

EntityInfo *EntityBase::ram_info_() {
  if (!this->flags_.info_in_ram) {
    this->info_ = new EntityInfo(progmem_load(this->info_));  // NOLINT(cppcoreguidelines-owning-memory)
    this->flags_.info_in_ram = true;
  }
  return const_cast<EntityInfo *>(this->info_);
}

void EntityBase::set_fallback_info_(EntityInfo *info) {
  StringRef fallback;
#ifdef USE_DEVICES
  if (info->device != nullptr) {
    fallback = StringRef(info->device->get_name());
  } else
#endif
  {
    // Bug-for-bug compatibility with OLD behavior:
    // - With MAC suffix: OLD code used App.get_friendly_name() directly (no fallback)
    // - Without MAC suffix: OLD code used pre-computed object_id with fallback to device name
    const auto &friendly = App.get_friendly_name();
    if constexpr (Application::is_name_add_mac_suffix_enabled()) {
      // MAC suffix enabled - use friendly_name directly (even if empty) for compatibility
      fallback = friendly;
    } else {
      // No MAC suffix - fallback to device name if friendly_name is empty
      fallback = !friendly.empty() ? friendly : App.get_name();
    }
  }
  info->name = ProgmemStringRef(fallback);
  info->key = fnv1_hash_bytes(fallback.c_str(), fallback.size());
  this->set_entity_info_(info);
  this->flags_.info_in_ram = true;
}

void EntityBase::configure_entity_(const char *name, uint32_t entity_key, uint32_t entity_fields) {
  EntityInfo *info = this->ram_info_();
  info->name = ProgmemStringRef(name, ESPHOME_strlen_P(name));
  info->fields = entity_fields;
  if (info->name.empty()) {
    info->fields |= 1UL << ENTITY_FIELD_FALLBACK_NAME_SHIFT;
    this->set_fallback_info_(info);
    return;
  }
  // 0: hash the name here
  info->key = entity_key != 0 ? entity_key : fnv1_hash_bytes(info->name.size(), name_reader(info->name));
  this->flags_.internal = (entity_fields >> ENTITY_FIELD_INTERNAL_SHIFT) & 1;
}

void EntityBase::set_internal(bool internal) {
  // Remove the after-setup path in 2027.3.0 and ignore the call instead.
  if (App.is_setup_complete()) {
    ESP_LOGE(TAG, "'%s': set_internal() after setup is undefined behavior, stops working in 2027.3.0",
             LOG_STR_ARG(this->get_log_name()));
  }
  this->flags_.internal = internal;
}

// Weak default lookup functions — overridden by generated code in main.cpp
__attribute__((weak)) const char *entity_device_class_lookup(uint8_t) { return ""; }
__attribute__((weak)) const char *entity_uom_lookup(uint8_t) { return ""; }
__attribute__((weak)) const char *entity_icon_lookup(uint8_t) { return ""; }

static ProgmemStringRef table_ref(const char *s) { return {s, ESPHOME_strlen_P(s)}; }

ProgmemStringRef EntityBase::get_device_class_progmem() const {
#ifdef USE_ENTITY_DEVICE_CLASS
  return table_ref(entity_device_class_lookup(this->field_<ENTITY_FIELD_DC_SHIFT, 0xFF>()));
#else
  return {};
#endif
}

const char *EntityBase::get_device_class_to([[maybe_unused]] std::span<char, MAX_DEVICE_CLASS_LENGTH> buffer) const {
#ifdef USE_ESP8266
  this->get_device_class_progmem().write_to(buffer.data(), buffer.size());
  return buffer.data();
#else
  return this->get_device_class_progmem().progmem_ptr();
#endif
}

// Entity unit of measurement (from index)
StringRef EntityBase::get_unit_of_measurement_ref() const {
#ifdef USE_ENTITY_UNIT_OF_MEASUREMENT
  return StringRef(entity_uom_lookup(this->field_<ENTITY_FIELD_UOM_SHIFT, 0xFF>()));
#else
  return StringRef(entity_uom_lookup(0));
#endif
}
ProgmemStringRef EntityBase::get_icon_progmem() const {
#ifdef USE_ENTITY_ICON
  return table_ref(entity_icon_lookup(this->field_<ENTITY_FIELD_ICON_SHIFT, 0xFF>()));
#else
  return {};
#endif
}

const char *EntityBase::get_icon_to([[maybe_unused]] std::span<char, MAX_ICON_LENGTH> buffer) const {
#ifdef USE_ESP8266
  this->get_icon_progmem().write_to(buffer.data(), buffer.size());
  return buffer.data();
#else
  return this->get_icon_progmem().progmem_ptr();
#endif
}

size_t EntityBase::write_object_id_to(char *buf, size_t buf_size) const {
  size_t len = this->write_name_to(buf, buf_size);
  for (size_t i = 0; i < len; i++) {
    buf[i] = to_sanitized_char(to_snake_case_char(buf[i]));
  }
  return len;
}

StringRef EntityBase::get_object_id_to(std::span<char, OBJECT_ID_MAX_LEN> buf) const {
  size_t len = this->write_object_id_to(buf.data(), buf.size());
  return StringRef(buf.data(), len);
}

// Named entities historically got this hash from Python codegen, which sanitized per UTF-8 code
// point; entities without their own name hashed their fallback name per byte at runtime.
uint32_t EntityBase::calc_old_object_id_hash_() const {
  return fnv1_hash_object_id(this->info_->name.size(), name_reader(this->info_->name), this->has_own_name());
}

void EntityBase::migrate_entity_preference_([[maybe_unused]] ESPPreferenceObject &pref, [[maybe_unused]] size_t size,
                                            [[maybe_unused]] uint32_t version) const {
#ifdef USE_PREFERENCE_KEY_LOOKUP
  // Sized for the largest in-tree entity preference (the 94 byte ld2450 Polygon), so migration never hits the heap
  SmallBufferWithHeapFallback<96> buffer(size);
  migrate_preference(pref, buffer.get(), size, this->old_preference_key_base_() ^ version,
                     this->entity_preference_key_(version));
#endif
}

ESPPreferenceObject EntityBase::make_entity_preference_(size_t size, uint32_t version) {
  auto pref = global_preferences->make_preference(size, this->entity_preference_key_(version));
  this->migrate_entity_preference_(pref, size, version);
  return pref;
}

ESPPreferenceObject EntityBase::make_entity_preference_(size_t size, uint32_t version, bool in_flash) {
  auto pref = global_preferences->make_preference(size, this->entity_preference_key_(version), in_flash);
#if defined(USE_ESP32_RTC_PREFERENCES) || defined(USE_LIBRETINY_RTC_PREFERENCES)
  // RTC storage is empty after every power loss, so migrating would restore the legacy flash copy on each cold boot
  if (!in_flash)
    return pref;
#endif
  this->migrate_entity_preference_(pref, size, version);
  return pref;
}

bool log_entity_header(const char *tag, const char *prefix, const char *type, const EntityBase *obj) {
  if (obj == nullptr)
    return false;
  ESP_LOGCONFIG(tag, "%s%s '%s'", prefix, type, LOG_STR_ARG(obj->get_log_name()));
  return true;
}

#ifdef USE_ENTITY_ICON
void log_entity_icon(const char *tag, const char *prefix, const EntityBase &obj) {
  ProgmemStringRef icon = obj.get_icon_progmem();
  if (!icon.empty()) {
    ESP_LOGCONFIG(tag, "%s  Icon: '%s'", prefix, icon.progmem_ptr());
  }
}
#endif

void log_entity_device_class(const char *tag, const char *prefix, const EntityBase &obj) {
  ProgmemStringRef dc = obj.get_device_class_progmem();
  if (!dc.empty()) {
    ESP_LOGCONFIG(tag, "%s  Device Class: '%s'", prefix, dc.progmem_ptr());
  }
}

void log_entity_unit_of_measurement(const char *tag, const char *prefix, const EntityBase &obj) {
  if (!obj.get_unit_of_measurement_ref().empty()) {
    ESP_LOGCONFIG(tag, "%s  Unit of Measurement: '%s'", prefix, obj.get_unit_of_measurement_ref().c_str());
  }
}

}  // namespace esphome
