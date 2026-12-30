#pragma once

#include <algorithm>
#include <cstring>
#include <string>

#include "esphome/components/http_request/http_request.h"

namespace esphome::http_request::testing {

// Serves one response body
class BodyContainer : public HttpContainer {
 public:
  int read(uint8_t *buf, size_t max_len) override {
    size_t len = std::min(max_len, this->body.size() - this->bytes_read_);
    std::memcpy(buf, this->body.data() + this->bytes_read_, len);
    this->bytes_read_ += len;
    return static_cast<int>(len);
  }
  void end() override {}
  std::string body;
};

}  // namespace esphome::http_request::testing
