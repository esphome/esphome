#pragma once

#include "esphome/core/defines.h"
#ifdef USE_UPDATE_CLIENT_CHECK

#include <cstdint>

namespace esphome::update {
class UpdateEntity;
}  // namespace esphome::update

namespace esphome::api {

/// Asks the connected update checkers, one after the other, to check an update manifest. The entity that owns it keeps
/// the timer: it waits as long as ask() or ask_next() returned, then calls ask_next().
class UpdateCheckRequester {
 public:
  /// Asks the checker after the first `asked` ones about this entity's manifest. Returns how many milliseconds to wait
  /// for its answer, or 0 when no checker is left. A manifest that lists versions instead of builds needs max_version,
  /// the newest one this device can use.
  uint32_t ask(update::UpdateEntity *update, const char *manifest_url, uint8_t asked, bool want_summary,
               const char *max_version = "");
  /// Without an answer, asks the same checker again if its send buffer was full, otherwise the next one; with
  /// retry_only, never the next one. Returns the same as ask().
  uint32_t ask_next(update::UpdateEntity *update, const char *manifest_url, bool want_summary, bool retry_only,
                    const char *max_version = "");
  /// Call when the check ends, with or without an answer
  void end() {
    this->asked_ = 0;
    this->restarted_ = false;
    this->retries_ = 0;
  }
  /// Whether a check that asked a checker has not ended yet
  bool is_pending() const { return this->asked_ != 0; }
  /// An answer to any other request is to be ignored
  uint8_t latest_request_id() const { return this->request_id_; }

 protected:
  uint8_t asked_ : 5 {0};       // checkers asked, at most MAX_API_CONNECTIONS; 0 when no check is pending
  bool restarted_ : 1 {false};  // this check already asked from the first checker again
  bool unsent_ : 1 {false};     // the last checker's send buffer was full
  uint8_t retries_{0};          // sends retried to that checker
  uint8_t moved_count_{0};      // APIServer::update_checkers_moved() at the last request
  uint8_t request_id_{0};
};

}  // namespace esphome::api
#endif  // USE_UPDATE_CLIENT_CHECK
