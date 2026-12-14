#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "esphome/components/http_request/http_request.h"
#include "esphome/core/hal.h"

namespace esphome::http_request::testing {

// A response that stays pending for a number of polls, then serves its body in fixed chunks
class FakeContainer : public HttpContainer {
 public:
  HttpRequestProgress poll() override {
    this->polls++;
    if (this->poll_delay_ms > 0)
      delay(this->poll_delay_ms);
    if (this->pending_polls > 0) {
      this->pending_polls--;
      return HttpRequestProgress::HTTP_REQUEST_PROGRESS_PENDING;
    }
    return this->result;
  }
  int read(uint8_t *buf, size_t max_len) override { return this->read_available(buf, max_len); }
  int read_available(uint8_t *buf, size_t max_len) override {
    if (this->stall)
      return 0;
    if (this->bytes_read_ >= this->fail_at)
      return -1;
    size_t len = std::min({max_len, this->chunk, this->body.size() - this->bytes_read_});
    std::memcpy(buf, this->body.data() + this->bytes_read_, len);
    this->bytes_read_ += len;
    return static_cast<int>(len);
  }
  void end() override { this->ends++; }

  int pending_polls{0};
  // Time each poll() blocks, like the first connect on ESP-IDF
  uint32_t poll_delay_ms{0};
  HttpRequestProgress result{HttpRequestProgress::HTTP_REQUEST_PROGRESS_DONE};
  std::string body;
  size_t chunk{512};
  bool stall{false};
  // Reads fail once this many bytes have been read
  size_t fail_at{SIZE_MAX};
  int polls{0};
  int ends{0};
};

class FakeHttpRequest : public HttpRequestComponent {
 public:
  std::shared_ptr<HttpContainer> begin(const char *url, const char *method, std::string &&body,
                                       const std::vector<Header> &request_headers,
                                       const std::vector<std::string> &lower_case_collect_headers,
                                       uint32_t timeout_ms) override {
    this->begins++;
    this->request_url = url;
    this->request_body = body;
    if (this->refuse)
      return nullptr;
    auto container = std::make_shared<FakeContainer>();
    container->status_code = 200;
    container->pending_polls = this->pending_polls;
    container->poll_delay_ms = this->poll_delay_ms;
    container->body = this->response_body;
    container->content_length = this->response_body.size();
    this->containers.push_back(container);
    return container;
  }

  int begins{0};
  std::string request_url;
  std::string request_body;
  bool refuse{false};
  int pending_polls{2};
  uint32_t poll_delay_ms{0};
  std::string response_body;
  std::vector<std::shared_ptr<FakeContainer>> containers;

 protected:
  std::shared_ptr<HttpContainer> perform(const char *url, const char *method, const std::string &body,
                                         const std::vector<Header> &request_headers,
                                         const std::vector<std::string> &lower_case_collect_headers,
                                         uint32_t timeout_ms) override {
    // The blocking path, used by the update platform: the response is ready at once.
    this->request_url = url;
    if (this->refuse)
      return nullptr;
    auto container = std::make_shared<FakeContainer>();
    container->status_code = 200;
    container->body = this->response_body;
    container->content_length = this->response_body.size();
    this->containers.push_back(container);
    return container;
  }
};

}  // namespace esphome::http_request::testing
