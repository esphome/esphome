#pragma once

#include <memory>
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/entity_base.h"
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
 protected:
  // First, so this byte uses the padding at the end of EntityBase
  UpdateState state_{UPDATE_STATE_UNKNOWN};

 public:
  void publish_state();

  void perform() { this->perform(false); }
  virtual void perform(bool force) = 0;
  virtual void check() = 0;
#ifdef USE_UPDATE_CLIENT_CHECK
  /// Main loop: an API client's answer to a manifest check; ignored unless this entity waits for one
  virtual void on_client_check(const ClientCheckResult &result) {}
  /// Main loop: a client connected. `asked` is the position of a new checker, counted from 1, or 0 for a client that
  /// reads the notes from the device. The entity decides whether it needs a check, or notes that a check dropped.
  virtual void begin_client_check(uint8_t asked) {}
#endif

  const UpdateInfo &update_info = update_info_;
  const UpdateState &state = state_;

  template<typename F> void add_on_state_callback(F &&callback) {
    this->state_callback_.add(std::forward<F>(callback));
  }
  Trigger<const UpdateInfo &> *get_update_available_trigger() {
    if (!update_available_trigger_) {
      update_available_trigger_ = std::make_unique<Trigger<const UpdateInfo &>>();
    }
    return update_available_trigger_.get();
  }

 protected:
  UpdateInfo update_info_;

  EntityCallbackManager<void()> state_callback_{};
  std::unique_ptr<Trigger<const UpdateInfo &>> update_available_trigger_{nullptr};
};

}  // namespace esphome::update
