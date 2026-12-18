#pragma once

namespace esphome::template_ {

/// An action function set by codegen; calling it does nothing when the key is not configured.
template<typename... Ts> class SetAction {
 public:
  using Fn = void (*)(const Ts &...);
  void set(Fn fn) { this->fn_ = fn; }
  void operator()(const Ts &...x) const {
    if (this->fn_ != nullptr)
      this->fn_(x...);
  }

 protected:
  Fn fn_{nullptr};
};

}  // namespace esphome::template_
