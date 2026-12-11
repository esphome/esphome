#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"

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

class UpdateEntity : public EntityBase {
 public:
  void publish_state();

  void perform() { this->perform(false); }
  virtual void perform(bool force) = 0;
  virtual void check() = 0;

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
