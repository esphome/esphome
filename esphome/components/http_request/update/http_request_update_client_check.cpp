#include "http_request_update.h"

#ifdef USE_UPDATE_CLIENT_CHECK
#include "esphome/components/api/api_server.h"

namespace esphome::http_request {

static constexpr uint32_t CLIENT_CHECK_TIMEOUT_MS = 60000;
// A busy checker's send buffer fills up; the same checker is tried again this often within the timeout
static constexpr uint32_t CLIENT_CHECK_RETRY_MS = 2000;
static constexpr uint8_t CLIENT_CHECK_MAX_RETRIES = CLIENT_CHECK_TIMEOUT_MS / CLIENT_CHECK_RETRY_MS;
static_assert(CLIENT_CHECK_MAX_RETRIES < 32 && MAX_API_CONNECTIONS < 32, "client check counts are 5 bit fields");

bool HttpRequestUpdate::ask_checker_(ClientCheck check, uint8_t asked) {
  // A client checks the manifest, which saves this device the memory of an HTTPS download. Its answer goes to the
  // entity by key, which skips internal entities.
  if (this->is_internal())
    return false;
  const uint8_t order = api::global_api_server->request_update_check(
      this, this->source_url_, asked, this->keep_client_summary_(), ++this->client_check_request_);
  if (order == 0)
    return false;
  const bool sent = (order & api::APIServer::UPDATE_CHECK_UNSENT) == 0;
  this->client_check_ = check;
  this->client_check_asked_ = order & ~api::APIServer::UPDATE_CHECK_UNSENT;  // at most MAX_API_CONNECTIONS
  // A checker whose send buffer was full is tried again in a moment
  this->client_check_unsent_ = !sent;
  if (sent)
    this->client_check_retries_ = 0;
  this->wait_for_answer_(sent ? CLIENT_CHECK_TIMEOUT_MS : CLIENT_CHECK_RETRY_MS);
  return true;
}

void HttpRequestUpdate::begin_client_check(uint8_t asked) {
  // Not checked since boot, or an update available, so a restarted client gets the release notes back
  if ((this->state_ != update::UPDATE_STATE_UNKNOWN && this->state_ != update::UPDATE_STATE_AVAILABLE) ||
      this->get_update_interval() == SCHEDULER_DONT_RUN || this->check_running_())
    return;
  if (asked == 0) {
    // A client that reads the result from the device connected: check now unless the boot wait will, or have a
    // checker bring back notes a check dropped
    if (this->state_ == update::UPDATE_STATE_UNKNOWN) {
#ifndef USE_UPDATE_SUMMARY  // with other readers the polls download on their own
      if (this->initial_check_remaining_ == 0)
        this->check_(false);
#endif
    } else if (this->update_info_.summary.empty()) {
      this->ask_checker_(ClientCheck::CLIENT_CHECK_NOTES_ONLY, 0);
    }
    return;
  }
  // The new checker, retried like any other when its send buffer is full. With the state known this only asks for
  // the notes again: no answer is no reason to download.
  this->ask_checker_(this->state_ == update::UPDATE_STATE_UNKNOWN ? ClientCheck::CLIENT_CHECK_FULL
                                                                  : ClientCheck::CLIENT_CHECK_NOTES_ONLY,
                     asked - 1);
}

bool HttpRequestUpdate::own_check_wanted_() const {
#ifdef USE_UPDATE_SUMMARY
  return true;
#else
  // Only API clients show the result, so with none connected the download waits for the first one
  return api::global_api_server->is_connected();
#endif
}

bool HttpRequestUpdate::keep_client_summary_() const {
  return this->get_update_interval() == SCHEDULER_DONT_RUN || api::global_api_server->update_summary_needed();
}

void HttpRequestUpdate::wait_for_answer_(uint32_t delay_ms) {
  this->client_check_moved_ = api::global_api_server->update_checkers_moved();
  this->set_timeout(CLIENT_CHECK_ID, delay_ms, [this]() { this->client_check_timed_out_(); });
}

void HttpRequestUpdate::client_check_timed_out_() {
  const ClientCheck check = this->client_check_;
  if (check == ClientCheck::CLIENT_CHECK_IDLE)
    return;  // the check ended; its timer was left to run out
  const bool installing = this->state_ == update::UPDATE_STATE_INSTALLING;
  const bool moved = api::global_api_server->update_checkers_moved() != this->client_check_moved_;
  // A checker whose send buffer was full, still connected and in its place, is sent the request again until the
  // timeout; one that left counts as asked
  if (this->client_check_unsent_ && !installing && !moved && ++this->client_check_retries_ < CLIENT_CHECK_MAX_RETRIES &&
      this->ask_checker_(check, this->client_check_asked_ - 1))
    return;
  this->client_check_retries_ = 0;
  // A notes-only refresh downloads nothing, and an install that started needs no check
  if (check == ClientCheck::CLIENT_CHECK_NOTES_ONLY || installing) {
    this->end_client_check_();
    return;
  }
  // The next checker not asked yet for this check; once all were asked, or one could not check, the device downloads
  // the manifest. After a checker left or moved in the client list the count starts again, once per check, so churn
  // cannot hold it open.
  uint8_t asked = this->client_check_asked_;
  if (!this->client_check_restarted_ && moved) {
    this->client_check_restarted_ = true;
    asked = 0;
  }
  if (check == ClientCheck::CLIENT_CHECK_FAILED || !this->ask_checker_(ClientCheck::CLIENT_CHECK_FULL, asked)) {
    const bool requested = this->client_check_requested_;
    this->end_client_check_();
    if (requested || this->own_check_wanted_())
      this->fetch_();
  }
}

}  // namespace esphome::http_request
#endif  // USE_UPDATE_CLIENT_CHECK
