#pragma once

namespace esphome::script::testing {

/// Stands in for the script a script.wait waits for.
class FakeScript {
 public:
  bool is_running() const { return this->running; }
  bool running{true};
};

}  // namespace esphome::script::testing
