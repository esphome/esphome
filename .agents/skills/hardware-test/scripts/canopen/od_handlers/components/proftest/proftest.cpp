#include "proftest.h"

#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

// NOLINTBEGIN: bench-only CANopen test node, the step table shares file-scope state
namespace esphome::proftest {

static const char *const TAG = "prof";
using canopen::CANopenNode;
using canopen::NMTCommand;
using S = SDOResult;

static ProfNode *instances[4];
static size_t n_instances = 0;
static uint32_t pass_count = 0, fail_count = 0;
static uint8_t pat1[120], pat2[120], pat3[200], dom_exp[300];
static uint8_t rbuf[512], rbuf2[512];

static ProfNode *find(uint8_t node_id) {
  for (size_t i = 0; i < n_instances; i++) {
    if (instances[i]->get_node_id() == node_id)
      return instances[i];
  }
  return nullptr;
}

static void check(const char *name, bool ok, uint32_t got, uint32_t exp) {
  if (ok) {
    pass_count++;
  } else {
    fail_count++;
  }
  ESP_LOGI(TAG, "CHK %s %s got=0x%x exp=0x%x t=%u", name, ok ? LOG_STR_LITERAL("PASS") : LOG_STR_LITERAL("FAIL"),
           (unsigned) got, (unsigned) exp, (unsigned) millis());
}

void note_hb(uint8_t node_id, uint32_t now) {
  ProfNode *p = find(node_id);
  if (p != nullptr)
    p->last_hb = now;
}

// default-context callback
static void on_reply(void *ctx, const SDOReply &rep) {
  auto *self = CANopenNode::from_context<ProfNode>(ctx);
  bool known = false;
  for (size_t i = 0; i < n_instances; i++)
    known |= instances[i] == self;
  if (!known) {
    ESP_LOGE(TAG, "CHK from_context FAIL ctx=%p self=%p not an instance", ctx, self);
    fail_count++;
    return;
  }
  self->complete(ctx, rep);
}

// custom context
struct Marker {
  const char *name;
  uint32_t calls{0};
  SDOResult last{S::SDO_RESULT_REJECTED};
  uint32_t value{0};
};
static Marker mark_a{"markA"}, mark_x{"markX"}, mark_y{"markY"};
static void on_marker(void *ctx, const SDOReply &rep) {
  auto *m = static_cast<Marker *>(ctx);
  m->calls++;
  m->last = rep.result;
  m->value = rep.value;
  ESP_LOGI(TAG, "MARKER %s result=%s value=0x%x t=%u", m->name, LOG_STR_ARG(canopen::sdo_result_to_string(rep.result)),
           (unsigned) rep.value, (unsigned) millis());
}

ProfNode::ProfNode(canopen::CANopenComponent *hub, uint8_t node_id, bool driver)
    : CANopenNode(hub, node_id), driver_(driver) {
  if (n_instances < 4)
    instances[n_instances++] = this;
}

void ProfNode::setup() {
  void *base = static_cast<CANopenNode *>(this);
  ESP_LOGI(TAG, "SETUP node=0x%02x component=%p canopen_node=%p offset=%d online=%d state=%s", this->node_id_,
           (void *) this, base, (int) ((uint8_t *) base - (uint8_t *) this), this->is_online(),
           LOG_STR_ARG(canopen::nmt_state_to_string(this->get_nmt_state())));
  if (!this->driver_)
    return;
  for (size_t i = 0; i < 120; i++) {
    pat1[i] = static_cast<uint8_t>(i * 3 + 1);
    pat2[i] = static_cast<uint8_t>(255 - i * 5);
  }
  for (size_t i = 0; i < 200; i++)
    pat3[i] = static_cast<uint8_t>(i ^ 0xA5);
  for (size_t i = 0; i < 300; i++)
    dom_exp[i] = static_cast<uint8_t>(i * 7 + 3);
}

void ProfNode::expect(const Req &r) {
  if (this->n_fifo_ < 24)
    this->fifo_[this->n_fifo_++] = r;
}

void ProfNode::drop_pending(const char *why) {
  for (size_t i = 0; i < this->n_fifo_; i++)
    check(this->fifo_[i].name, false, 0xFFFFFFFF, 0);
  if (this->n_fifo_ > 0) {
    ESP_LOGW(TAG, "node 0x%02x: %u requests without callback (%s)", this->node_id_, (unsigned) this->n_fifo_, why);
  }
  this->n_fifo_ = 0;
}

void ProfNode::complete(void *ctx, const SDOReply &rep) {
  this->n_replies++;
  ESP_LOGI(TAG, "REPLY node=0x%02x ctx=%p self=%p raw_cast=%p result=%s abort=0x%08x value=0x%x size=%u len=%u t=%u",
           this->node_id_, ctx, (void *) this, ctx, LOG_STR_ARG(canopen::sdo_result_to_string(rep.result)),
           (unsigned) rep.abort_code, (unsigned) rep.value, rep.size, (unsigned) rep.len, (unsigned) millis());
  if (this->n_fifo_ == 0) {
    check("unexpected-callback", false, (uint32_t) rep.result, 0);
    return;
  }
  Req r = this->fifo_[0];
  for (size_t i = 1; i < this->n_fifo_; i++)
    this->fifo_[i - 1] = this->fifo_[i];
  this->n_fifo_--;
  bool ok = rep.result == r.res;
  if (ok && (r.res == S::SDO_RESULT_ABORT || r.res == S::SDO_RESULT_TIMEOUT))
    ok = rep.abort_code == r.abort;
  if (ok && r.check_value)
    ok = rep.value == r.value;
  if (ok && r.data != nullptr)
    ok = rep.len == r.len && rep.data != nullptr && std::memcmp(rep.data, r.data, r.len) == 0;
  // the context is the CANopenNode subobject, not the component
  ok = ok && ctx == static_cast<CANopenNode *>(this) && ctx != static_cast<void *>(this);
  check(r.name, ok,
        r.res == S::SDO_RESULT_ABORT || r.res == S::SDO_RESULT_TIMEOUT ? rep.abort_code
        : r.data != nullptr                                            ? rep.len
                                                                       : rep.value,
        r.res == S::SDO_RESULT_ABORT || r.res == S::SDO_RESULT_TIMEOUT ? r.abort
        : r.data != nullptr                                            ? r.len
                                                                       : r.value);
}

void ProfNode::on_node_online() {
  this->n_online++;
  this->t_online = millis();
  ESP_LOGI(TAG, "HOOK node=0x%02x online n=%u state=%s t=%u", this->node_id_, (unsigned) this->n_online,
           LOG_STR_ARG(canopen::nmt_state_to_string(this->get_nmt_state())), (unsigned) this->t_online);
}
void ProfNode::on_node_offline() {
  this->n_offline++;
  this->t_offline = millis();
  this->prev_hb = this->last_hb;
  ESP_LOGI(TAG, "HOOK node=0x%02x offline n=%u gap_since_hb=%u online=%d t=%u", this->node_id_,
           (unsigned) this->n_offline, (unsigned) (this->t_offline - this->last_hb), this->is_online(),
           (unsigned) this->t_offline);
}
void ProfNode::on_node_nmt_changed(NMTState state) {
  this->n_nmt++;
  this->last_nmt = state;
  ESP_LOGI(TAG, "HOOK node=0x%02x nmt_changed %s n=%u get=%s t=%u", this->node_id_,
           LOG_STR_ARG(canopen::nmt_state_to_string(state)), (unsigned) this->n_nmt,
           LOG_STR_ARG(canopen::nmt_state_to_string(this->get_nmt_state())), (unsigned) millis());
}
void ProfNode::on_node_reset() {
  this->n_reset++;
  this->t_reset = millis();
  ESP_LOGI(TAG, "HOOK node=0x%02x reset n=%u online=%d t=%u", this->node_id_, (unsigned) this->n_reset,
           this->is_online(), (unsigned) this->t_reset);
}
void ProfNode::on_node_emcy(const canopen::Emergency &e) {
  this->n_emcy++;
  this->last_emcy_code = e.error_code;
  this->last_emcy_reg = e.error_register;
  ESP_LOGI(TAG, "HOOK node=0x%02x emcy code=0x%04x reg=0x%02x data=%02x%02x%02x%02x%02x n=%u t=%u", this->node_id_,
           e.error_code, e.error_register, e.manufacturer_data[0], e.manufacturer_data[1], e.manufacturer_data[2],
           e.manufacturer_data[3], e.manufacturer_data[4], (unsigned) this->n_emcy, (unsigned) millis());
}

// ---- driver (on the node 0x20 instance) ----
struct Snap {
  uint32_t on, off, nmt, rst, emcy;
};
static Snap snap(ProfNode *p) { return {p->n_online, p->n_offline, p->n_nmt, p->n_reset, p->n_emcy}; }
static Snap s20, s21, s22;
static uint32_t replies_at_cancel;
static void take() {
  s20 = snap(find(0x20));
  s21 = snap(find(0x21));
  s22 = snap(find(0x22));
}
static void trigger(ProfNode *p, uint8_t cmd) {
  uint8_t d[1] = {cmd};
  bool ok = p->get_canopen()->send_frame(0x7E3, d, 1);
  ESP_LOGI(TAG, "TRIGGER %u sent %d t=%u", cmd, ok, (unsigned) millis());
}
static Req val(const char *n, uint32_t v) { return Req{n, S::SDO_RESULT_SUCCESS, 0, true, v, nullptr, 0}; }
static Req okw(const char *n) { return Req{n, S::SDO_RESULT_SUCCESS, 0, false, 0, nullptr, 0}; }
static Req ab(const char *n, uint32_t code) { return Req{n, S::SDO_RESULT_ABORT, code, false, 0, nullptr, 0}; }
static Req dat(const char *n, const uint8_t *d, size_t l) { return Req{n, S::SDO_RESULT_SUCCESS, 0, false, 0, d, l}; }

static int step = 0;
static uint32_t next_t = 0, deadline = 0;
static uint32_t phase_t = 0;

static void phase(const char *name) {
  phase_t = millis();
  ESP_LOGI(TAG, "PHASE %s t=%u", name, (unsigned) phase_t);
}

// returns ms to wait before the next step, 0 = done
static uint32_t run_step(int i) {
  ProfNode *p = find(0x20), *q = find(0x21), *z = find(0x22);
  bool sent = false;
  switch (i) {
    case 0:
      phase("sdo");
      check("p20-online-at-start", p->is_online() && p->is_operational(), p->is_online(), 1);
      check("p21-online-at-start", q->is_online(), q->is_online(), 1);
      check("p22-unmonitored",
            !z->is_online() && z->get_nmt_state() == NMTState::NMT_STATE_UNKNOWN && !z->is_operational(),
            (uint32_t) z->get_nmt_state(), 255);
      p->expect(okw("S1 w2100"));
      p->write_sdo<uint32_t>(0x2100, 0, 0xA1B2C3D4, on_reply);
      return 300;
    case 1:
      p->expect(val("S2 r2100", 0xA1B2C3D4));
      p->read_sdo<uint32_t>(0x2100, 0, on_reply);
      return 300;
    case 2:
      p->expect(okw("S3 w2101-120-seg"));
      p->write_sdo_data(0x2101, 0, pat1, 120, on_reply);
      return 300;
    case 3:
      p->expect(dat("S4 r2101-120-seg", pat1, 120));
      p->read_sdo_data(0x2101, 0, rbuf, 200, on_reply);
      return 300;
    case 4:
      p->expect(ab("S5 w2102-2000-VALUE_HIGH", 0x06090031));
      p->write_sdo<uint32_t>(0x2102, 0, 2000, on_reply);
      return 300;
    case 5:
      p->expect(ab("S6 w2102-13-HARDWARE", 0x06060000));
      p->write_sdo<uint32_t>(0x2102, 0, 13, on_reply);
      return 300;
    case 6:
      p->expect(ab("S7 w2102-14-INVALID_VALUE", 0x06090030));
      p->write_sdo<uint32_t>(0x2102, 0, 14, on_reply);
      return 300;
    case 7:
      p->expect(okw("S8 w2102-21"));
      p->write_sdo<uint32_t>(0x2102, 0, 21, on_reply);
      p->expect(ab("S9 r2102-HARDWARE", 0x06060000));
      p->read_sdo<uint32_t>(0x2102, 0, on_reply);
      p->expect(okw("S10 w2102-22"));
      p->write_sdo<uint32_t>(0x2102, 0, 22, on_reply);
      p->expect(ab("S11 r2102-DATA_TRANSFER", 0x08000020));
      p->read_sdo<uint32_t>(0x2102, 0, on_reply);
      p->expect(val("S12 r2102-22", 22));
      p->read_sdo<uint32_t>(0x2102, 0, on_reply);
      return 300;
    case 8:
      p->expect(ab("S13 w2103-READ_ONLY", 0x06010002));
      p->write_sdo<uint32_t>(0x2103, 0, 1, on_reply);
      p->expect(val("S14 r2103", 0x5A5A0003));
      p->read_sdo<uint32_t>(0x2103, 0, on_reply);
      p->expect(ab("S15 r2106-WRITE_ONLY", 0x06010001));
      p->read_sdo<uint32_t>(0x2106, 0, on_reply);
      p->expect(okw("S16 w2106"));
      p->write_sdo<uint32_t>(0x2106, 0, 77, on_reply);
      return 300;
    case 9:
      p->expect(okw("S17 w2104-plain"));
      p->write_sdo<uint32_t>(0x2104, 0, 0x0BADF00D, on_reply);
      p->expect(val("S18 r2104-plain", 0x0BADF00D));
      p->read_sdo<uint32_t>(0x2104, 0, on_reply);
      p->expect(okw("S19 w2108-plain-seg"));
      p->write_sdo_data(0x2108, 0, pat2, 120, on_reply);
      p->expect(dat("S20 r2108-plain-seg", pat2, 120));
      p->read_sdo_data(0x2108, 0, rbuf2, 200, on_reply);
      return 300;
    case 10:
      p->expect(okw("S21 w2107s1"));
      p->write_sdo<uint16_t>(0x2107, 1, 0x1111, on_reply);
      p->expect(okw("S22 w2107s2"));
      p->write_sdo<uint16_t>(0x2107, 2, 0x2222, on_reply);
      p->expect(val("S23 r2107s1", 0x1111));
      p->read_sdo<uint16_t>(0x2107, 1, on_reply);
      p->expect(val("S24 r2107s2", 0x2222));
      p->read_sdo<uint16_t>(0x2107, 2, on_reply);
      p->expect(val("S25 r2107s0", 2));
      p->read_sdo<uint8_t>(0x2107, 0, on_reply);
      return 300;
    case 11:
      p->expect(dat("S26 r2105-domain-300", dom_exp, 300));
      p->read_sdo_data(0x2105, 0, rbuf, 512, on_reply);
      p->expect(okw("S27 w2105-domain-200"));
      p->write_sdo_data(0x2105, 0, pat3, 200, on_reply);
      return 300;
    case 12:
      p->expect(ab("S28 w2100-u16-DATA_SHORT", 0x06070013));
      p->write_sdo<uint16_t>(0x2100, 0, 0x1234, on_reply);
      p->expect(ab("S29 r2199-NOT_EXIST", 0x06020000));
      p->read_sdo<uint32_t>(0x2199, 0, on_reply);
      p->expect(ab("S30 r2100s9-SUB_NOT_EXIST", 0x06090011));
      p->read_sdo<uint32_t>(0x2100, 9, on_reply);
      p->expect(okw("S36 w2109-set-before-add"));
      p->write_sdo<uint32_t>(0x2109, 0, 0x13572468, on_reply);
      p->expect(val("S37 r2109-set-before-add", 0x13572468));
      p->read_sdo<uint32_t>(0x2109, 0, on_reply);
      p->expect(val("S31 r2100-after-errors", 0xA1B2C3D4));
      p->read_sdo<uint32_t>(0x2100, 0, on_reply);
      return 300;
    case 13:
      q->expect(val("S32 p21-r2100", 0x21212121));
      q->read_sdo<uint32_t>(0x2100, 0, on_reply);
      q->expect(ab("S33 p21-r2101-NOT_EXIST", 0x06020000));
      q->read_sdo<uint32_t>(0x2101, 0, on_reply);
      z->expect(Req{"S34 p22-TIMEOUT", S::SDO_RESULT_TIMEOUT, 0x05040000, false, 0, nullptr, 0});
      z->read_sdo<uint32_t>(0x1000, 0, on_reply);
      p->read_sdo<uint32_t>(0x2100, 0, on_marker, &mark_a);
      return 1500;
    case 14:
      check("S35 custom-context",
            mark_a.calls == 1 && mark_a.last == S::SDO_RESULT_SUCCESS && mark_a.value == 0xA1B2C3D4, mark_a.calls, 1);
      trigger(p, 9);
      // in flight when step 15 cancels it (300 bytes, ~11 segments)
      p->read_sdo_data(0x2105, 0, rbuf2, 512, on_reply);
      return 80;
    case 15: {
      phase("cancel");
      replies_at_cancel = p->n_replies;
      p->cancel_sdo();
      ESP_LOGI(TAG, "cancelled in-flight domain read t=%u", (unsigned) millis());
      // default-context requests of p (one segmented, in flight first) are dropped; q's and the marker's are not
      p->read_sdo_data(0x2101, 0, rbuf, 200, on_reply);
      p->read_sdo<uint32_t>(0x2100, 0, on_reply);
      p->read_sdo<uint32_t>(0x2104, 0, on_reply);
      p->read_sdo<uint32_t>(0x2104, 0, on_marker, &mark_x);
      q->expect(val("C1 p21-survives", 0x21212121));
      q->read_sdo<uint32_t>(0x2100, 0, on_reply);
      p->cancel_sdo();
      return 2000;
    }
    case 16:
      check("C2 p20-default-dropped", p->n_replies == replies_at_cancel, p->n_replies - replies_at_cancel, 0);
      check("C3 marker-survives", mark_x.calls == 1 && mark_x.last == S::SDO_RESULT_SUCCESS, mark_x.calls, 1);
      p->read_sdo<uint32_t>(0x2100, 0, on_marker, &mark_y);
      p->read_sdo<uint32_t>(0x2101, 0, on_marker, &mark_y);
      p->expect(val("C4 default-survives-cancel(markY)", 0xA1B2C3D4));
      p->read_sdo<uint32_t>(0x2100, 0, on_reply);
      p->cancel_sdo(&mark_y);
      return 2000;
    case 17:
      check("C5 markY-dropped", mark_y.calls == 0, mark_y.calls, 0);
      phase("nmt");
      take();
      sent = p->send_nmt(NMTCommand::NMT_COMMAND_STOP);
      check("N0 send_nmt-stop", sent, sent, 1);
      return 1500;
    case 18:
      check("N1 p20-nmt-stopped",
            p->n_nmt == s20.nmt + 1 && p->last_nmt == NMTState::NMT_STATE_STOPPED &&
                p->get_nmt_state() == NMTState::NMT_STATE_STOPPED && p->is_online() && !p->is_operational(),
            (uint32_t) p->get_nmt_state(), 4);
      check("N1 p21-untouched", q->n_nmt == s21.nmt, q->n_nmt - s21.nmt, 0);
      p->send_nmt(NMTCommand::NMT_COMMAND_PRE_OPERATIONAL);
      return 1500;
    case 19:
      check("N2 p20-nmt-preop", p->n_nmt == s20.nmt + 2 && p->last_nmt == NMTState::NMT_STATE_PRE_OPERATIONAL,
            (uint32_t) p->last_nmt, 127);
      p->send_nmt(NMTCommand::NMT_COMMAND_START);
      return 1500;
    case 20:
      check("N3 p20-nmt-operational", p->n_nmt == s20.nmt + 3 && p->is_operational(), (uint32_t) p->last_nmt, 5);
      check("N3 p21-untouched", q->n_nmt == s21.nmt, q->n_nmt - s21.nmt, 0);
      check("N3 no-online-offline", p->n_online == s20.on && p->n_offline == s20.off, p->n_online - s20.on, 0);
      q->send_nmt(NMTCommand::NMT_COMMAND_STOP);
      return 1500;
    case 21:
      check("N4 p21-nmt-stopped", q->n_nmt == s21.nmt + 1 && q->last_nmt == NMTState::NMT_STATE_STOPPED,
            (uint32_t) q->last_nmt, 4);
      check("N4 p20-untouched", p->n_nmt == s20.nmt + 3, p->n_nmt - s20.nmt, 3);
      q->send_nmt(NMTCommand::NMT_COMMAND_START);
      return 1500;
    case 22:
      check("N5 p21-operational", q->is_operational() && q->n_nmt == s21.nmt + 2, (uint32_t) q->last_nmt, 5);
      phase("emcy");
      take();
      trigger(p, 1);
      return 1000;
    case 23:
      check("E1 p20-emcy", p->n_emcy == s20.emcy + 1 && p->last_emcy_code == 0x1234 && p->last_emcy_reg == 0x01,
            p->last_emcy_code, 0x1234);
      check("E1 p21-emcy", q->n_emcy == s21.emcy + 1 && q->last_emcy_code == 0x2121, q->last_emcy_code, 0x2121);
      check("E1 p22-none", z->n_emcy == s22.emcy, z->n_emcy, 0);
      phase("bootup-raw");
      take();
      trigger(p, 2);
      return 1500;
    case 24:
      check("B1 p20-reset", p->n_reset == s20.rst + 1, p->n_reset - s20.rst, 1);
      check("B1 p20-online-again", p->n_online == s20.on + 1 && p->is_online(), p->n_online - s20.on, 1);
      check("B1 p21-none", q->n_reset == s21.rst && q->n_online == s21.on, q->n_reset - s21.rst, 0);
      take();
      trigger(p, 3);
      return 1500;
    case 25:
      check("B2 p21-reset", q->n_reset == s21.rst + 1 && q->n_online == s21.on + 1, q->n_reset - s21.rst, 1);
      check("B2 p20-none", p->n_reset == s20.rst && p->n_online == s20.on, p->n_reset - s20.rst, 0);
      take();
      phase("hold-b");
      return 9000;
    case 26: {
      uint32_t g20 = p->t_offline - p->prev_hb, g21 = q->t_offline - q->prev_hb;
      check("H1 p20-offline-once", p->n_offline == s20.off + 1, p->n_offline - s20.off, 1);
      check("H1 p20-timeout-1500-not-3000", g20 >= 1450 && g20 <= 1650, g20, 1500);
      check("H1 p21-offline-once", q->n_offline == s21.off + 1, q->n_offline - s21.off, 1);
      check("H1 p21-timeout-1000-not-2500", g21 >= 950 && g21 <= 1150, g21, 1000);
      check("H1 p20-reset+online", p->n_reset >= s20.rst + 1 && p->n_online == s20.on + 1 && p->is_online(),
            p->n_online - s20.on, 1);
      check("H1 p21-reset+online", q->n_reset >= s21.rst + 1 && q->n_online == s21.on + 1 && q->is_online(),
            q->n_online - s21.on, 1);
      check("H1 p22-none", z->n_offline == 0 && z->n_online == 0 && z->n_reset == 0, z->n_online, 0);
      phase("reset-node");
      take();
      sent = p->send_nmt(NMTCommand::NMT_COMMAND_RESET_NODE);
      check("R0 send_nmt-reset", sent, sent, 1);
      return 5000;
    }
    case 27:
      check("R1 p20-reset", p->n_reset >= s20.rst + 1 && p->is_online(), p->n_reset - s20.rst, 1);
      ESP_LOGI(TAG, "R1 p21 reset %u (same device, reboots too)", (unsigned) (q->n_reset - s21.rst));
      p->expect(val("R2 r2100-after-reboot", 0x20202000));
      p->read_sdo<uint32_t>(0x2100, 0, on_reply);
      return 1000;
    case 28:
      trigger(find(0x20), 9);
      for (size_t k = 0; k < n_instances; k++) {
        ProfNode *n = instances[k];
        ESP_LOGI(TAG, "COUNTS node=0x%02x online=%u offline=%u nmt=%u reset=%u emcy=%u", n->get_node_id(),
                 (unsigned) n->n_online, (unsigned) n->n_offline, (unsigned) n->n_nmt, (unsigned) n->n_reset,
                 (unsigned) n->n_emcy);
      }
      ESP_LOGI(TAG, "PHASE done pass=%u fail=%u t=%u", (unsigned) pass_count, (unsigned) fail_count,
               (unsigned) millis());
      return 0;
  }
  return 0;
}

void ProfNode::loop() {
  if (!this->driver_ || step < 0)
    return;
  uint32_t now = App.get_loop_component_start_time();
  if (step == 0 && next_t == 0) {
    // start once both peers are online for 3 s
    if (!(this->is_online() && find(0x21)->is_online()))
      return;
    next_t = now + 3000;
    deadline = next_t;
    return;
  }
  if ((int32_t) (now - next_t) < 0)
    return;
  bool busy = false;
  for (size_t k = 0; k < n_instances; k++)
    busy |= instances[k]->pending() > 0;
  if (busy && (int32_t) (now - deadline) < 0)
    return;
  if (busy) {
    for (size_t k = 0; k < n_instances; k++)
      instances[k]->drop_pending("deadline");
  }
  uint32_t wait = run_step(step);
  if (wait == 0) {
    step = -1;
    return;
  }
  step++;
  next_t = now + wait;
  deadline = now + wait + 4000;
}

}  // namespace esphome::proftest
// NOLINTEND
