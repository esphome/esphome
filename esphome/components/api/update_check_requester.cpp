#include "update_check_requester.h"

#ifdef USE_UPDATE_CLIENT_CHECK
#include "api_server.h"
#include "esphome/components/update/update_entity.h"

namespace esphome::api {

static constexpr uint32_t ANSWER_TIMEOUT_MS = 60000;
// A checker whose send buffer is full is tried again this often within the timeout
static constexpr uint32_t RETRY_MS = 2000;
static constexpr uint8_t MAX_RETRIES = ANSWER_TIMEOUT_MS / RETRY_MS;
static_assert(MAX_API_CONNECTIONS < 32, "asked_ is a 5 bit field");

uint32_t UpdateCheckRequester::ask(update::UpdateEntity *update, const char *manifest_url, uint8_t asked,
                                   bool want_summary, [[maybe_unused]] const char *max_version) {
  // The answer goes to the entity by key, which skips internal entities
  if (update->is_internal())
    return 0;
  uint8_t order = 0;
  for (const auto &client : global_api_server->active_clients()) {
    if (!client->is_update_checker() || order++ < asked)
      continue;
    UpdateCheckRequest msg;
    msg.key = update->get_entity_key();
    msg.manifest_url = StringRef(manifest_url);
    msg.chip_family = ProgmemStringRef(ESPHOME_PSTR(ESPHOME_VARIANT), sizeof(ESPHOME_VARIANT) - 1);
    msg.want_summary = want_summary;
    msg.request_id = ++this->request_id_;
#ifdef USE_UPDATE_CLIENT_CHECK_MAX_VERSION
    msg.max_version = StringRef(max_version);
#endif
#ifdef USE_DEVICES
    msg.device_id = update->get_device_id();
#endif
    this->asked_ = order;
    this->moved_count_ = global_api_server->update_checkers_moved();
    this->unsent_ = !client->send_message(msg);
    return this->unsent_ ? RETRY_MS : ANSWER_TIMEOUT_MS;
  }
  return 0;
}

uint32_t UpdateCheckRequester::ask_next(update::UpdateEntity *update, const char *manifest_url, bool want_summary,
                                        bool retry_only, const char *max_version) {
  uint8_t asked = this->asked_;
  const bool moved = global_api_server->update_checkers_moved() != this->moved_count_;
  // A checker that left or changed place is not asked again
  if (this->unsent_ && !moved && ++this->retries_ < MAX_RETRIES) {
    asked--;
  } else if (retry_only) {
    return 0;
  } else {
    this->retries_ = 0;
    // The order of checkers changed, so start from the first again; only once per check, or clients that keep
    // reconnecting would stop it from ever ending
    if (moved && !this->restarted_) {
      this->restarted_ = true;
      asked = 0;
    }
  }
  return this->ask(update, manifest_url, asked, want_summary, max_version);
}

}  // namespace esphome::api
#endif  // USE_UPDATE_CLIENT_CHECK
