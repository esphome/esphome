#pragma once
// Test-only CANopenNode subclass for the esphome#23440 bench test. Component first, so the CANopenNode subobject is
// not at offset 0 and from_context() matters.
#include "esphome/core/component.h"
#include "esphome/components/canopen/canopen.h"
#include "esphome/components/canopen/canopen_node.h"

namespace esphome::proftest {

using canopen::NMTState;
using canopen::SDOReply;
using canopen::SDOResult;

struct Req {
  const char *name;
  SDOResult res;
  uint32_t abort;
  bool check_value;
  uint32_t value;
  const uint8_t *data;  // expected bytes (buffer reads)
  size_t len;
};

class ProfNode : public Component, public canopen::CANopenNode {
 public:
  ProfNode(canopen::CANopenComponent *hub, uint8_t node_id, bool driver);
  void setup() override;
  void loop() override;

  // expectation for the next default-context callback of this node
  void expect(const Req &r);
  void complete(void *ctx, const SDOReply &rep);
  size_t pending() const { return this->n_fifo_; }
  void drop_pending(const char *why);

  uint32_t n_online{0}, n_offline{0}, n_nmt{0}, n_reset{0}, n_emcy{0}, n_replies{0};
  NMTState last_nmt{NMTState::NMT_STATE_UNKNOWN};
  uint16_t last_emcy_code{0};
  uint8_t last_emcy_reg{0};
  uint32_t t_offline{0}, t_online{0}, t_reset{0};
  uint32_t last_hb{0};
  uint32_t prev_hb{0};  // heartbeat before the last OFFLINE

 protected:
  void on_node_online() override;
  void on_node_offline() override;
  void on_node_nmt_changed(NMTState state) override;
  void on_node_reset() override;
  void on_node_emcy(const canopen::Emergency &emergency) override;

  bool driver_;
  Req fifo_[24];
  size_t n_fifo_{0};
};

// from the hub's on_heartbeat (YAML)
void note_hb(uint8_t node_id, uint32_t now);

}  // namespace esphome::proftest
