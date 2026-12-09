#include "update_entity.h"
#include "esphome/core/defines.h"
#include "esphome/core/controller_registry.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#if defined(USE_API) && defined(USE_UPDATE)
#include "esphome/components/api/api_server.h"
#endif

namespace esphome::update {

ESPHOME_LOG_TAG(TAG, "update");

// Update state strings indexed by UpdateState enum (0-3): UNKNOWN, NO UPDATE, UPDATE AVAILABLE, INSTALLING
PROGMEM_STRING_TABLE(UpdateStateStrings, "UNKNOWN", "NO UPDATE", "UPDATE AVAILABLE", "INSTALLING");

const LogString *update_state_to_string(UpdateState state) {
  return UpdateStateStrings::get_log_str(state, UpdateState::UPDATE_STATE_UNKNOWN);
}

#ifndef USE_UPDATE_SUMMARY
bool UpdateEntity::summary_needed() {
#if defined(USE_API) && defined(USE_UPDATE)  // the update component can be loaded with no update entity
  return api::global_api_server->update_summary_needed();
#else
  return false;
#endif
}
#endif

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

}  // namespace esphome::update
