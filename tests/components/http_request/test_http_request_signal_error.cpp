#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "esphome/components/http_request/http_request.h"

namespace esphome::http_request::testing {

class IdleHttpRequest : public HttpRequestComponent {
 protected:
  std::shared_ptr<HttpContainer> perform(const char * /*url*/, const char * /*method*/, const std::string & /*body*/,
                                         const std::vector<Header> & /*request_headers*/,
                                         const std::vector<std::string> & /*collect_headers*/,
                                         uint32_t /*timeout_ms*/) override {
    return nullptr;
  }
};

TEST(HttpRequestSignalErrorTest, AnotherTaskLeavesTheStatusToTheMainLoop) {
  static IdleHttpRequest http;  // outlives the timeout that clears the status
  ASSERT_FALSE(http.status_has_error());
  std::thread worker([]() { http.signal_error(); });
  worker.join();
  EXPECT_FALSE(http.status_has_error());
  App.scheduler.call(millis());
  EXPECT_TRUE(http.status_has_error());
  http.status_clear_error();
}

TEST(HttpRequestSignalErrorTest, TheMainLoopSetsTheStatusAtOnce) {
  static IdleHttpRequest http;  // outlives the timeout that clears the status
  ASSERT_TRUE(is_main_loop_thread());
  http.signal_error();
  EXPECT_TRUE(http.status_has_error());
  http.status_clear_error();
}

}  // namespace esphome::http_request::testing
