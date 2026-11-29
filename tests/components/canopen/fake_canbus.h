#pragma once

#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "esphome/components/canopen/canopen.h"
#include "esphome/components/host/preferences.h"
#include "esphome/core/application.h"

namespace esphome::canopen::testing {

inline canbus::CanFrame make_frame(uint32_t can_id, const std::vector<uint8_t> &data) {
  canbus::CanFrame f{};
  f.can_id = can_id;
  f.can_data_length_code = data.size();
  std::copy(data.begin(), data.end(), f.data);
  return f;
}

// moves the loop clock (App.get_loop_component_start_time()) forward, which the SDO client reads
inline void advance_loop_clock(uint32_t ms) {
  LoopBlockingGuard clock{nullptr, nullptr, App.get_loop_component_start_time() + ms};
}

// the static host preferences, empty: a node with PDOs keeps its parameters there (request_pdos(storage=True))
inline void setup_test_preferences() {
#ifdef USE_HOST  // the gtests run on host; clang-tidy also checks them for other platforms
  host::setup_preferences();
  host::host_preferences->reset();
#endif
}

// writes value through the entry's handler, as an SDO download would
template<typename T> OdResult write_value(ObjectDictionary &od, uint16_t index, uint8_t sub, T value) {
  return od.write(index, sub, &value, sizeof(value));
}

// an OD handler that overrides only od_write(): reads use the storage, writes are counted; value can be the
// entry's storage
struct CountingObject : OdObject {
  uint32_t value{0};
  int writes{0};
  uint8_t last_sub{0};
  OdResult od_write(OdStream stream, const void *buf, size_t count, size_t *done) {
    this->writes++;
    this->last_sub = stream.sub();
    return stream.write_original(buf, count, done);
  }
};

// records the frames the hub sends
class FakeCanbus : public canbus::Canbus {
 public:
  struct Frame {
    uint32_t can_id;
    std::vector<uint8_t> data;
  };
  std::vector<Frame> sent;
  // refuse frames, as with full TX buffers
  bool busy{false};
  // runs inside send_message(), before the frame is taken or refused (as a driver's log handler would)
  std::function<void(uint32_t can_id)> on_send;
  // received frames, handed out by loop()
  std::deque<canbus::CanFrame> rx;

  void queue(uint32_t can_id, const std::vector<uint8_t> &data) { this->rx.push_back(make_frame(can_id, data)); }

  size_t count(uint32_t can_id) const {
    size_t n = 0;
    for (const auto &f : this->sent)
      n += f.can_id == can_id;
    return n;
  }
  const Frame *find(uint32_t can_id) const {
    for (const auto &f : this->sent) {
      if (f.can_id == can_id)
        return &f;
    }
    return nullptr;
  }

 protected:
  bool setup_internal() override { return true; }
  canbus::Error send_message(canbus::CanFrame *frame) override {
    if (this->on_send) {
      auto hook = this->on_send;  // the hook may clear itself
      hook(frame->can_id);
    }
    if (this->busy)
      return canbus::ERROR_ALLTXBUSY;
    this->sent.push_back({frame->can_id, {frame->data, frame->data + frame->can_data_length_code}});
    return canbus::ERROR_OK;
  }
  canbus::Error read_message(canbus::CanFrame *frame) override {
    if (this->rx.empty())
      return canbus::ERROR_NOMSG;
    *frame = this->rx.front();
    this->rx.pop_front();
    return canbus::ERROR_OK;
  }
};

// the OD table codegen emits per hub (canopen.request_od() and the hub's own entries), large enough for every test
using TestOdTable = OdTable<32, 24, 24, 128, 8>;

// an ObjectDictionary with its table, as codegen sets it up
class TestOd : public ObjectDictionary {
 public:
  TestOd() { this->set_table(&this->table_); }

 protected:
  TestOdTable table_;
};

class TestHub : public CANopenComponent {
 public:
  // frames queued in the CANopenNode driver, waiting to be sent
  uint16_t tx_count() const { return this->co_->CANmodule->CANtxCount; }
  explicit TestHub(canbus::Canbus *canbus, uint8_t node_id = 0x10) : CANopenComponent(canbus, node_id) {
    this->od_.set_table(&this->od_table_);
  }
  // a received frame, as the canbus callback delivers it (processed right away)
  void frame(uint32_t can_id, const std::vector<uint8_t> &data) { this->on_frame_(make_frame(can_id, data)); }
  void frame(const canbus::CanFrame &f) { this->on_frame_(f); }
  // the hub's event sources, raised as CANopenNode's heartbeat consumer / frame callbacks do
  void node_event(uint8_t node_id, NodeEvent event, NMTState state) { this->node_event_(node_id, event, state); }
  void emcy(uint8_t node_id, const Emergency &emergency) { this->emcy_callback_.call(node_id, emergency); }
#ifdef USE_CANOPEN_PDO
  // what codegen does for canopen.request_pdos(hub, rpdos=, tpdos=): a table of disabled PDOs, RPDOs first
  void reserve_pdos(uint8_t rpdos, uint8_t tpdos) {
    ASSERT_LE(rpdos + tpdos, this->pdo_table_.size());
    this->set_pdo_table(this->pdo_table_.data(), rpdos, tpdos);
  }
#endif

 protected:
  TestOdTable od_table_;
#ifdef USE_CANOPEN_PDO
  std::array<PdoParams, 8> pdo_table_{};
#endif
};

// A hub without node id (only its SDO client sends) on a FakeCanbus, recording the replies of its requests.
// Requests to node 0x21 go out on 0x621, its replies come on 0x5A1.
class SdoTest : public ::testing::Test {
 protected:
  FakeCanbus bus_;
  TestHub hub_{&this->bus_, CANopenComponent::NO_NODE_ID};
  std::vector<SDOReply> replies_;
  std::string data_;  // reply.data, copied during the callback
  uint16_t response_timeout_ms_{20};

  void SetUp() override {
    this->hub_.set_response_timeout(this->response_timeout_ms_);
    this->hub_.setup();
    ASSERT_FALSE(this->hub_.is_failed());
  }

  static void on_reply(void *context, const SDOReply &reply) {
    auto *self = static_cast<SdoTest *>(context);
    self->replies_.push_back(reply);
    if (reply.data != nullptr)
      self->data_.assign(reinterpret_cast<const char *>(reply.data), reply.len);
  }

  std::vector<std::vector<uint8_t>> requests_(uint32_t can_id = 0x621) const {
    std::vector<std::vector<uint8_t>> out;
    for (const auto &f : this->bus_.sent) {
      if (f.can_id == can_id)
        out.push_back(f.data);
    }
    return out;
  }

  // moves the loop clock the hub reads forward
  static void advance_(uint32_t ms) { advance_loop_clock(ms); }

  // long enough for the response timeout to end a transfer
  void wait_for_timeout_() {
    for (int i = 0; i < 60; i++) {
      this->hub_.loop();
      advance_(1);
    }
  }
};

}  // namespace esphome::canopen::testing
