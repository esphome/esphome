#pragma once

#include "bedjet_codec.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::bedjet {

// Forward declare BedJetHub
class BedJetHub;

class BedJetClient : public Parented<BedJetHub> {
 public:
  virtual void on_status(const BedjetStatusPacket *data) = 0;
  virtual void on_bedjet_state(bool is_ready) = 0;
  // Called from the hub's dump_config(); not dump_config() so Component children don't print twice
  virtual void dump_child_config() {}

 protected:
  friend BedJetHub;
  virtual const LogString *describe() const = 0;
};

}  // namespace esphome::bedjet
