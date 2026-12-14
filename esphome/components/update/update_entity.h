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
  StringRef firmware_url;
  StringRef md5;
  StringRef release_url;
  StringRef summary;
};
#endif

class UpdateEntity : public EntityBase {
 public:
  void publish_state();

  void perform() { this->perform(false); }
  virtual void perform(bool force) = 0;
  virtual void check() = 0;
#ifdef USE_UPDATE_CLIENT_CHECK
  /// Manifest an API client is asked to check
  virtual const char *get_manifest_url() const { return nullptr; }
#endif
  /// Whether a check must keep the release notes: MQTT, an automation or an API client that does not check update
  /// manifests reads them. Main loop only.
#ifdef USE_UPDATE_SUMMARY
  static bool summary_needed() { return true; }
#else
  static bool summary_needed();
#endif
#ifdef USE_UPDATE_CLIENT_CHECK
  /// Main loop: an API client's answer to a manifest check; ignored unless this entity waits for one
  virtual void on_client_check(const ClientCheckResult &result) {}
  /// Main loop: true when the entity, not checked since boot or with an update available, now waits for the answer
  /// of a new checker the caller asks, which makes `asked` checkers asked for this check
  virtual bool begin_client_check(uint8_t asked) { return false; }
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
  UpdateState state_{UPDATE_STATE_UNKNOWN};
  UpdateInfo update_info_;

  EntityCallbackManager<void()> state_callback_{};
  std::unique_ptr<Trigger<const UpdateInfo &>> update_available_trigger_{nullptr};
};

}  // namespace esphome::update
