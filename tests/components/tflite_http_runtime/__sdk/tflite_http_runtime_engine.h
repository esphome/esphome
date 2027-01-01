#pragma once

#include <atomic>

namespace esphome::tflite_http_runtime_testing {

/// What the doubles do next, and what they still hold.
struct Engine {
  std::atomic<bool> hold_download{false};  // blocks the task in the download
  std::atomic<bool> download_succeeds{true};
  std::atomic<bool> load_succeeds{true};
  std::atomic<bool> unload_succeeds{true};
  std::atomic<unsigned> failing_inference{0};  // counted from 1 in each run
  std::atomic<unsigned> downloads{0};
  std::atomic<unsigned> models{0};  // downloaded models still in RAM
  std::atomic<unsigned> arenas{0};  // loaded models
};
inline Engine engine;

}  // namespace esphome::tflite_http_runtime_testing
