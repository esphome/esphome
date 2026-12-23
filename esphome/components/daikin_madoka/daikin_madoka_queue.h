#pragma once

#include <utility>
#include "daikin_madoka_protocol.h"

namespace esphome::daikin_madoka {

static constexpr uint16_t CMD_SET_SETTING_STATUS = 0x4020;
static constexpr uint16_t CMD_SET_OPERATION_MODE = 0x4030;
static constexpr uint16_t CMD_SET_SETPOINT = 0x4040;
static constexpr uint16_t CMD_SET_FAN_SPEED = 0x4050;

struct Query {
  uint16_t cmd;
  QueryArgs args;
  bool requires_profile{false};
  uint8_t failures{0};
};

/// One poll (five GETs) plus one entry per SET. Polls wait for the queue to drain.
class QueryQueue {
 public:
  bool enqueue(uint16_t cmd, std::span<const uint8_t> args, bool requires_profile = false) {
    Query *same = nullptr;
    const auto rank = command_rank(cmd, requires_profile);
    for (auto &queued : this->entries_) {
      if (queued.cmd == cmd) {
        same = &queued;
      } else if (same != nullptr && rank != UNORDERED && command_rank(queued.cmd, requires_profile) < rank) {
        // An older slot may precede a prerequisite added by the new request.
        std::swap(*same, queued);
        same = &queued;
      }
    }
    if (same != nullptr && merge_args(same->args, args)) {
      same->requires_profile = requires_profile;
      same->failures = 0;
      return true;
    }
    Query query{.cmd = cmd, .args = {}, .requires_profile = requires_profile};
    if (same == nullptr && merge_args(query.args, args) && this->entries_.push(query)) {
      return true;
    }
    if (requires_profile) {
      this->cancel_dependents_(cmd);
    }
    return false;
  }

  /// Drop only profile-dependent writes after three failed submissions. OFF always retries.
  bool write_failed() {
    auto &query = this->entries_.front();
    if (!query.requires_profile || ++query.failures < 3) {
      return false;
    }
    this->cancel_dependents_(query.cmd);
    this->entries_.pop();
    return true;
  }

  bool cancel_profile() {
    bool cancelled = false;
    for (auto &query : this->entries_) {
      if (query.requires_profile && !query.args.empty()) {
        query.args = {};
        cancelled = true;
      }
    }
    return cancelled;
  }

  bool has_pending() {
    // Cancelled entries have no arguments. Even a GET carries a two-byte selector.
    while (!this->entries_.empty() && this->entries_.front().args.empty()) {
      this->entries_.pop();
    }
    return !this->entries_.empty();
  }

  const Query &front() const { return this->entries_.front(); }
  void pop() { this->entries_.pop(); }
  void clear() { this->entries_.clear(); }
  auto begin() const { return this->entries_.begin(); }
  auto end() const { return this->entries_.end(); }

 protected:
  static constexpr uint8_t UNORDERED = 3;

  // Mode precedes power. An adaptive start also needs the target between the two.
  static uint8_t command_rank(uint16_t cmd, bool adaptive) {
    switch (cmd) {
      case CMD_SET_OPERATION_MODE:
        return 0;
      case CMD_SET_SETPOINT:
        return adaptive ? 1 : UNORDERED;
      case CMD_SET_SETTING_STATUS:
        return 2;
      default:
        return UNORDERED;
    }
  }

  void cancel_dependents_(uint16_t cmd) {
    // A target validated for Heat may be invalid if the unit remains in Heat/Cool.
    const auto failed_rank = command_rank(cmd, true);
    for (auto &queued : this->entries_) {
      if (queued.requires_profile && command_rank(queued.cmd, true) > failed_rank) {
        queued.args = {};
      }
    }
  }

  StaticRingBuffer<Query, 9> entries_;
};

}  // namespace esphome::daikin_madoka
