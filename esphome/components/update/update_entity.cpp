#include "update_entity.h"
#include "esphome/core/defines.h"
#include "esphome/core/controller_registry.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

namespace esphome::update {

ESPHOME_LOG_TAG(TAG, "update");

// Update state strings indexed by UpdateState enum (0-3): UNKNOWN, NO UPDATE, UPDATE AVAILABLE, INSTALLING
PROGMEM_STRING_TABLE(UpdateStateStrings, "UNKNOWN", "NO UPDATE", "UPDATE AVAILABLE", "INSTALLING");

const LogString *update_state_to_string(UpdateState state) {
  return UpdateStateStrings::get_log_str(state, UpdateState::UPDATE_STATE_UNKNOWN);
}

void UpdateEntity::publish_state() {
  ESP_LOGV(TAG,
           "'%s' >>\n"
           "  Current Version: %s",
           LOG_STR_ARG(this->get_log_name()), this->update_info_.current_version.c_str());

  if (!this->update_info_.md5.empty()) {
    ESP_LOGV(TAG, "  Latest Version: %s", this->update_info_.latest_version.c_str());
  }
  if (!this->update_info_.firmware_url.empty()) {
    ESP_LOGV(TAG, "  Firmware URL: %s", this->update_info_.firmware_url.c_str());
  }

  ESP_LOGV(TAG, "  Title: %s", this->update_info_.title.c_str());
  if (!this->update_info_.summary.empty()) {
    ESP_LOGV(TAG, "  Summary: %s", this->update_info_.summary.c_str());
  }
  if (!this->update_info_.release_url.empty()) {
    ESP_LOGV(TAG, "  Release URL: %s", this->update_info_.release_url.c_str());
  }

  if (this->update_info_.has_progress) {
    ESP_LOGV(TAG, "  Progress: %.0f%%", this->update_info_.progress);
  }

  this->set_has_state(true);
  this->state_callback_.call();
#if defined(USE_UPDATE) && defined(USE_CONTROLLER_REGISTRY)
  ControllerRegistry::notify_update(this);
#endif
}

// Remove in 2027.7.0
Trigger<const UpdateInfo &> *UpdateEntity::get_update_available_trigger() {
  // Platforms not yet calling notify_update_available_() fire this trigger; pass it on to the callbacks
  struct Forwarder final : Action<const UpdateInfo &> {
    explicit Forwarder(UpdateEntity *parent) : parent(parent) { this->automation.add_action(this); }
    void play(const UpdateInfo &info) override {
#ifdef USE_UPDATE_AVAILABLE_CALLBACK
      this->parent->update_available_callback_.call(info);
#endif
    }
    UpdateEntity *parent;
    Trigger<const UpdateInfo &> trigger;
    Automation<const UpdateInfo &> automation{&this->trigger};
  };
  if (this->legacy_update_available_trigger_ == nullptr) {
    auto *forwarder = new Forwarder(this);  // NOLINT(cppcoreguidelines-owning-memory)
    this->legacy_update_available_trigger_ = &forwarder->trigger;
  }
  return this->legacy_update_available_trigger_;
}

}  // namespace esphome::update
