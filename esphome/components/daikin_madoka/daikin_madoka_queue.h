#pragma once

#include <array>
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
    for (auto &queued : this->entries_) {
      if (queued.cmd == cmd) {
        same = &queued;
        break;
      }
    }
    Query query{.cmd = cmd, .args = {}, .requires_profile = requires_profile};
    if (!merge_args(same != nullptr ? same->args : query.args, args) ||
        (same == nullptr && !this->entries_.push(query))) {
      if (requires_profile) {
        this->cancel_dependents_(cmd);
      }
      return false;
    }
    if (same != nullptr) {
      same->requires_profile = requires_profile;
      same->failures = 0;
    }
    if (command_rank(cmd, requires_profile) != UNORDERED) {
      this->order_start_();
    }
    return true;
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

  bool has_dependent_start() const {
    for (const auto &query : this->entries_) {
      if (query.cmd == CMD_SET_SETTING_STATUS && query.requires_profile && !query.args.empty()) {
        return true;
      }
    }
    return false;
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

  // A new edit can arrive after the previous target was sent but before power-on.
  // Rebuild dependencies on inserts and replacements, leaving unrelated slots in place.
  void order_start_() {
    std::array<Query *, UNORDERED> steps{};
    size_t count = 0;
    bool has_target = false;
    for (auto &queued : this->entries_) {
      const auto rank = command_rank(queued.cmd, queued.requires_profile);
      if (rank == UNORDERED || queued.args.empty() ||
          (queued.cmd == CMD_SET_SETTING_STATUS && (queued.args.size() != 3 || queued.args[2] == 0))) {
        continue;
      }
      has_target |= queued.cmd == CMD_SET_SETPOINT;
      steps[count++] = &queued;
      for (size_t i = count - 1; i > 0 && command_rank(steps[i - 1]->cmd, true) > rank; --i) {
        std::swap(*steps[i - 1], *steps[i]);
      }
    }
    if (has_target) {
      for (size_t i = 0; i < count; ++i) {
        steps[i]->requires_profile = true;
      }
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
