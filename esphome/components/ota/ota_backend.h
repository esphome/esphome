#pragma once

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#ifdef USE_OTA_COMPONENT_STATE_LISTENER
#include <vector>
#endif

namespace esphome::ota {

#ifdef OTA_PARTITION_TABLE_CALLBACK_COUNT
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
extern StaticCallbackManager<OTA_PARTITION_TABLE_CALLBACK_COUNT, void()> partition_table_callbacks;

/// Run a callback just before an OTA update replaces the partition table, on the task that runs the update.
/// ESP-IDF then frees every esp_partition_t, so a component that keeps one stops using it. Each callback needs one
/// ota.request_partition_table_callback() in code generation.
template<typename F> void add_partition_table_callback(F &&callback) {
  partition_table_callbacks.add(std::forward<F>(callback));
}
#endif

enum OTAResponseTypes {
  OTA_RESPONSE_OK = 0x00,
  OTA_RESPONSE_REQUEST_AUTH = 0x01,
  OTA_RESPONSE_REQUEST_SHA256_AUTH = 0x02,

  OTA_RESPONSE_HEADER_OK = 0x40,
  OTA_RESPONSE_AUTH_OK = 0x41,
  OTA_RESPONSE_UPDATE_PREPARE_OK = 0x42,
  OTA_RESPONSE_BIN_MD5_OK = 0x43,
  OTA_RESPONSE_RECEIVE_OK = 0x44,
  OTA_RESPONSE_UPDATE_END_OK = 0x45,
  OTA_RESPONSE_SUPPORTS_COMPRESSION = 0x46,
  OTA_RESPONSE_CHUNK_OK = 0x47,
  OTA_RESPONSE_FEATURE_FLAGS = 0x48,

  OTA_RESPONSE_ERROR_MAGIC = 0x80,
  OTA_RESPONSE_ERROR_UPDATE_PREPARE = 0x81,
  OTA_RESPONSE_ERROR_AUTH_INVALID = 0x82,
  OTA_RESPONSE_ERROR_WRITING_FLASH = 0x83,
  OTA_RESPONSE_ERROR_UPDATE_END = 0x84,
  OTA_RESPONSE_ERROR_INVALID_BOOTSTRAPPING = 0x85,
  OTA_RESPONSE_ERROR_WRONG_CURRENT_FLASH_CONFIG = 0x86,
  OTA_RESPONSE_ERROR_WRONG_NEW_FLASH_CONFIG = 0x87,
  OTA_RESPONSE_ERROR_ESP8266_NOT_ENOUGH_SPACE = 0x88,
  OTA_RESPONSE_ERROR_ESP32_NOT_ENOUGH_SPACE = 0x89,
  OTA_RESPONSE_ERROR_NO_UPDATE_PARTITION = 0x8A,
  OTA_RESPONSE_ERROR_MD5_MISMATCH = 0x8B,
  OTA_RESPONSE_ERROR_RP2040_NOT_ENOUGH_SPACE = 0x8C,
  OTA_RESPONSE_ERROR_SIGNATURE_INVALID = 0x8D,
  OTA_RESPONSE_ERROR_UNSUPPORTED_OTA_TYPE = 0x8E,
  OTA_RESPONSE_ERROR_PARTITION_TABLE_VERIFY = 0x8F,
  OTA_RESPONSE_ERROR_PARTITION_TABLE_UPDATE = 0x90,
  OTA_RESPONSE_ERROR_BOOTLOADER_VERIFY = 0x91,
  OTA_RESPONSE_ERROR_BOOTLOADER_UPDATE = 0x92,
  OTA_RESPONSE_ERROR_VERSION_DOWNGRADE = 0x93,
  OTA_RESPONSE_ERROR_ENCRYPTION_REQUIRED = 0x94,
  OTA_RESPONSE_ERROR_UPDATE_BUSY = 0x95,
  OTA_RESPONSE_ERROR_DELTA_BASE_MISMATCH = 0x96,
  OTA_RESPONSE_ERROR_DELTA_PATCH = 0x97,
  OTA_RESPONSE_ERROR_UNKNOWN = 0xFF,
};

/** Compare two dotted-numeric version strings (such as "1.2.3").
 *
 * Returns true when @p candidate represents a strictly older (lower) firmware
 * version than @p reference. Each dot-separated component is parsed as an
 * integer and compared left-to-right; absent trailing components count as 0,
 * so "1.2" and "1.2.0" are equal. Equal versions return false so that
 * re-flashing the same version is permitted.
 *
 * Used for software OTA downgrade protection. Inputs come from the project
 * version embedded in the signed firmware image, which is validated to be
 * dotted-numeric at config time. Non-digit characters terminate a component.
 */
bool version_is_older(const char *candidate, const char *reference);

// 64 KiB flash block; the erase granularity the ESP-IDF backend erases ahead with.
static constexpr size_t OTA_BLOCK_ERASE_SIZE = 64 * 1024;

/** Target erased watermark for lazy block erase-ahead.
 *
 * Rounds the write end offset up to a block boundary, clamped to the partition
 * size. Platform-independent so the arithmetic is host-testable.
 */
constexpr size_t next_erase_end(size_t write_end, size_t partition_size) {
  const size_t rounded = (write_end + OTA_BLOCK_ERASE_SIZE - 1) & ~(OTA_BLOCK_ERASE_SIZE - 1);
  return rounded < partition_size ? rounded : partition_size;
}

/// True if [a_offset, a_offset + a_size) and [b_offset, b_offset + b_size) share at least one byte.
constexpr bool ranges_overlap(uint32_t a_offset, uint32_t a_size, uint32_t b_offset, uint32_t b_size) {
  return a_size != 0 && b_size != 0 &&
         (a_offset >= b_offset ? a_offset - b_offset < b_size : b_offset - a_offset < a_size);
}

enum OTAState {
  OTA_COMPLETED = 0,
  OTA_STARTED,
  OTA_IN_PROGRESS,
  OTA_ABORT,
  OTA_ERROR,
};

enum OTAType : uint8_t {
  OTA_TYPE_UPDATE_APP = 0x00,
  OTA_TYPE_UPDATE_PARTITION_TABLE = 0x01,
  OTA_TYPE_UPDATE_BOOTLOADER = 0x02,
  OTA_TYPE_UPDATE_APP_DELTA = 0x03,
};

/// Serializes flash updates. Taken in begin(), released when the backend is destroyed, or kept until
/// reboot after a successful end(). Also for components writing the update partition outside OTA.
class UpdateLock {
 public:
  UpdateLock() = default;
  ~UpdateLock() { this->release(); }
  UpdateLock(const UpdateLock &) = delete;
  UpdateLock &operator=(const UpdateLock &) = delete;

  /// Returns false if held elsewhere.
  bool try_acquire();
  void release();
  bool is_held() const { return this->held_; }
  /// Keep the lock set until reboot; is_held() becomes false.
  void hold_until_reboot() { this->held_ = false; }
  /// True while an update is being written or a committed one awaits reboot.
  static bool any_held();

 protected:
  /// Tests only.
  static void force_release();

  bool held_{false};
};

// The OTA backend method surface. Exactly one backend exists per build,
// selected in ota_backend_factory.h where this concept is asserted on
// make_ota_backend()'s return type. Semantics beyond the signatures:
// - begin: prepare for an image of the given size; 0 means the size is unknown
//   (web_server upload) and the backend allows the largest image it can take.
//   ota_type defaults to an app update, so both call forms must be accepted.
// - set_update_md5: expected digest of the incoming image, hex string.
// - write: consume the next chunk without modifying it; the caller may reuse it
//   (the deflate OTA window is also back reference history). end: finalize and
//   mark bootable.
// - abort: safe to call in any state, including after end().
// - supports_compression: constexpr, whether a gzip image is stored as is and
//   inflated at reboot.
template<typename T>
concept OTABackendContract = requires(T backend, size_t image_size, uint8_t *data, size_t len, const char *md5) {
  { backend.begin(image_size, OTA_TYPE_UPDATE_APP) } -> std::same_as<OTAResponseTypes>;
  { backend.begin(image_size) } -> std::same_as<OTAResponseTypes>;
  backend.set_update_md5(md5);
  { backend.write(data, len) } -> std::same_as<OTAResponseTypes>;
  { backend.end() } -> std::same_as<OTAResponseTypes>;
  backend.abort();
  { T::supports_compression() } -> std::same_as<bool>;
  // The value must be a constant expression
  typename std::bool_constant<T::supports_compression()>;
};

#ifdef USE_OTA_COMPONENT_STATE_LISTENER
/// Deprecated, use OTAGlobalStateListener. Removed in 2027.7.0.
class OTAStateListener {
 public:
  virtual void on_ota_state(OTAState state, float progress, uint8_t error) = 0;

 protected:
  ~OTAStateListener() = default;
};
#endif

class OTAComponent : public Component {
#ifdef USE_OTA_STATE_LISTENER
 public:
#ifdef USE_OTA_COMPONENT_STATE_LISTENER
  // Remove before 2027.7.0
  ESPDEPRECATED("Use get_global_ota_callback()->add_global_state_listener() (ota.request_ota_global_state_listener()) "
                "instead. Removed in 2027.7.0",
                "2027.1.0")
  void add_state_listener(OTAStateListener *listener) { this->state_listeners_.push_back(listener); }
#endif
#ifdef OTA_STATE_CALLBACK_COUNT
  /// For the generated on_* automations: codegen sizes the list, so other code should use
  /// add_global_state_listener() (request_ota_global_state_listener()).
  /// One list serves every OTA component and runs before the listeners; each callback checks component and
  /// is_failed() itself.
  template<typename F> static void add_state_callback(F &&callback) { state_callbacks.add(std::forward<F>(callback)); }
#endif

 protected:
  void notify_state_(OTAState state, float progress, uint8_t error);

  /** Notify state with deferral to main loop (for thread safety).
   *
   * This should be used by OTA implementations that run in separate tasks
   * (like web_server OTA) to ensure listeners execute in the main loop.
   */
  void notify_state_deferred_(OTAState state, float progress, uint8_t error);

#ifdef USE_OTA_COMPONENT_STATE_LISTENER
  std::vector<OTAStateListener *> state_listeners_;
#endif
#ifdef OTA_STATE_CALLBACK_COUNT
  static StaticCallbackManager<OTA_STATE_CALLBACK_COUNT, void(OTAState, float, uint8_t, OTAComponent *)>
      state_callbacks;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
#endif
#endif
};

#ifdef USE_OTA_STATE_LISTENER

/** Listener interface for global OTA state changes (includes OTA component pointer).
 *
 * Used by OTAGlobalCallback to aggregate state from multiple OTA components.
 */
class OTAGlobalStateListener {
 public:
  virtual void on_ota_global_state(OTAState state, float progress, uint8_t error, OTAComponent *component) = 0;

 protected:
  ~OTAGlobalStateListener() = default;
};

/** Global callback that aggregates OTA state from all OTA components.
 *
 * OTA components call notify_ota_state() directly with their pointer,
 * which forwards the event to all registered global listeners.
 */
class OTAGlobalCallback {
 public:
  // One slot per ota.request_ota_global_state_listener() or request_ota_state_listeners() call
  SLOT_LIST(OTAGlobalStateListener, global_listeners_, add_global_state_listener, ESPHOME_OTA_GLOBAL_LISTENER_COUNT)

  void notify_ota_state(OTAState state, float progress, uint8_t error, OTAComponent *component) {
    for (auto *listener : this->global_listeners_) {
      listener->on_ota_global_state(state, progress, error, component);
    }
  }
};

OTAGlobalCallback *get_global_ota_callback();

// OTA implementations should use:
// - notify_state_() when already in main loop (e.g., esphome OTA)
// - notify_state_deferred_() when in separate task (e.g., web_server OTA)
// This ensures proper listener execution in all contexts.
#endif
}  // namespace esphome::ota
