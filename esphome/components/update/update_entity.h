#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"
#ifdef USE_UPDATE_CLIENT_CHECK
#include "esphome/core/string_ref.h"
#endif

namespace esphome::update {

struct UpdateInfo {
  std::string latest_version;
  std::string current_version;
  std::string title;
  std::string summary;
  std::string release_url;
  std::string firmware_url;
  std::string md5;
  bool has_progress{false};
  float progress{0};
};

enum UpdateState : uint8_t {
  UPDATE_STATE_UNKNOWN,
  UPDATE_STATE_NO_UPDATE,
  UPDATE_STATE_AVAILABLE,
  UPDATE_STATE_INSTALLING,
};

const LogString *update_state_to_string(UpdateState state);

#ifdef USE_UPDATE_CLIENT_CHECK
/// A manifest an API client read for the device, its fields as the manifest has them
struct ClientCheckResult {
  StringRef latest_version;
  StringRef title;
  StringRef release_url;
  StringRef summary;
  StringRef firmware_path;  // ota.path as in the manifest
  uint32_t request_id;
};
#endif

class UpdateEntity : public EntityBase {
 public:
  void publish_state();

  void perform() { this->perform(false); }
  virtual void perform(bool force) = 0;
  virtual void check() = 0;
#ifdef USE_UPDATE_CLIENT_CHECK
  /// Main loop: an API client's answer to a manifest check; ignored unless this entity waits for one
  virtual void on_client_check(const ClientCheckResult &result) {}
  /// Main loop: a client connected. A new checker, the `asked`-th, is asked about an entity not checked since boot or
  /// with an update available; with `asked` 0 a client that reads the notes from the device connected, and a checker
  /// is asked for notes a check dropped.
  virtual void begin_client_check(uint8_t asked) {}
#endif

  const UpdateInfo &update_info = update_info_;
  const UpdateState &state = state_;

  template<typename F> void add_on_state_callback(F &&callback) {
    this->state_callback_.add(std::forward<F>(callback));
  }
#ifdef USE_UPDATE_AVAILABLE_CALLBACK
  /// Called with the update info each time a new update becomes available
  template<typename F> void add_on_update_available_callback(F &&callback) {
    this->update_available_callback_.add(std::forward<F>(callback));
  }
#endif
  ESPDEPRECATED(
      "Fire with notify_update_available_() and listen with add_on_update_available_callback(). Removed in 2027.7.0.",
      "2027.1.0")
  Trigger<const UpdateInfo &> *get_update_available_trigger();

 protected:
  UpdateState state_{UPDATE_STATE_UNKNOWN};
  UpdateInfo update_info_;

  /// True when notify_update_available_() has anything to run
  bool has_update_available_listeners_() const {
#ifdef USE_UPDATE_AVAILABLE_CALLBACK
    if (!this->update_available_callback_.empty())
      return true;
#endif
    return this->legacy_update_available_trigger_ != nullptr;
  }

  /// Runs the on_update_available automations with the current update info
  void notify_update_available_() {
    // Remove in 2027.7.0: the legacy trigger passes the info on to the callbacks itself
    if (this->legacy_update_available_trigger_ != nullptr) {
      this->legacy_update_available_trigger_->trigger(this->update_info_);
      return;
    }
#ifdef USE_UPDATE_AVAILABLE_CALLBACK
    this->update_available_callback_.call(this->update_info_);
#endif
  }

  EntityCallbackManager<void()> state_callback_{};
#ifdef USE_UPDATE_AVAILABLE_CALLBACK
  LazyCallbackManager<void(const UpdateInfo &)> update_available_callback_;
#endif
  // Remove in 2027.7.0 with get_update_available_trigger()
  Trigger<const UpdateInfo &> *legacy_update_available_trigger_{nullptr};
};

}  // namespace esphome::update
