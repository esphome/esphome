#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "esphome/components/http_request/http_request.h"
#include "esphome/core/base_automation.h"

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
  // Like ESP-IDF, which is done with a chunked body before anyone has read it
  bool is_read_complete() const override { return this->received || HttpContainer::is_read_complete(); }

  bool received{false};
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

  // The only request in flight, as the tests that use this send one
  const PendingRequest *request() const { return this->requests_; }

 protected:
  std::shared_ptr<HttpContainer> perform(const char *url, const char *method, const std::string &body,
                                         const std::vector<Header> &request_headers,
                                         const std::vector<std::string> &lower_case_collect_headers,
                                         uint32_t timeout_ms) override {
    return nullptr;
  }
};

// The URL lambda must be stateless, so the stop it makes is set up through this
struct UrlStop {
  Automation<> *target{nullptr};
  int calls{0};
  int stop_at_call{0};
};

UrlStop &url_stop() {
  static UrlStop state;
  return state;
}

const char *url_that_can_stop() {
  UrlStop &state = url_stop();
  if (++state.calls == state.stop_at_call)
    state.target->stop();
  return "http://example.invalid/";
}

class CountAction : public Action<> {
 public:
  explicit CountAction(int *count) : count_(count) {}

 protected:
  void play() override { (*this->count_)++; }
  int *count_;
};

// What the on_response and on_error callbacks saw; callbacks are plain functions, so this is static
struct Results {
  int responses{0};
  int errors{0};
  std::string body;
  bool c_str_terminated{false};
  // Set by the tests that check the receive buffer from inside the callback
  const FakeHttpRequest *http{nullptr};
  bool buffer_freed{false};
  // Run after the count, as further actions of the automation would be
  std::function<void()> after_response;
  std::function<void()> after_error;
};

Results &results() {
  static Results state;
  return state;
}

void count_response(const std::shared_ptr<HttpContainer> & /*response*/) {
  results().responses++;
  if (results().after_response)
    results().after_response();
}

void store_body(const std::shared_ptr<HttpContainer> & /*response*/, const StringRef &body) {
  results().responses++;
  results().body = body.str();
  results().c_str_terminated = std::strlen(body.c_str()) == body.size();
}

void store_body_copy(const std::shared_ptr<HttpContainer> & /*response*/, std::string &body) {
  results().responses++;
  results().body = body;
  results().buffer_freed = results().http->request()->buf == nullptr;
}

void count_error() {
  results().errors++;
  if (results().after_error)
    results().after_error();
}

class HttpRequestSendActionTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->action_.set_url([]() -> std::string { return "http://example.invalid/"; });
    this->action_.set_method([]() -> const char * { return "GET"; });
    this->action_.set_max_response_buffer_size(1024);
    this->automation_.add_actions({&this->action_, &this->next_});
    url_stop() = UrlStop{&this->automation_};
    results() = Results{};
    this->action_.set_on_response(count_response);
    this->action_.set_on_error(count_error);
  }

  // One pass of the main loop
  void loop_() {
    LoopBlockingGuard guard{nullptr, nullptr, millis()};
    this->http_.loop();
  }

  void run_until_idle_() {
    for (int i = 0; i != 100 && this->automation_.is_running(); i++)
      this->loop_();
  }

  void capture_response_() {
    this->action_.set_capture_response([]() { return true; });
    this->action_.set_on_response_with_body(store_body);
  }

  FakeHttpRequest http_;
  HttpRequestSendAction<> action_{&this->http_};
  int next_count_{0};
  CountAction next_{&this->next_count_};
  Trigger<> trigger_;
  Automation<> automation_{&this->trigger_};

  int &responses_{results().responses};
  int &errors_{results().errors};
  std::string &body_{results().body};
};

TEST_F(HttpRequestSendActionTest, ChainWaitsForTheResponse) {
  this->trigger_.trigger();
  EXPECT_EQ(this->http_.begins, 1);
  EXPECT_TRUE(this->automation_.is_running());
  EXPECT_EQ(this->next_count_, 0);

  this->loop_();
  this->loop_();
  EXPECT_EQ(this->next_count_, 0);
  EXPECT_EQ(this->responses_, 0);

  this->loop_();
  EXPECT_EQ(this->responses_, 1);
  EXPECT_EQ(this->errors_, 0);
  EXPECT_EQ(this->next_count_, 1);
  EXPECT_EQ(this->http_.containers[0]->ends, 1);
  EXPECT_FALSE(this->automation_.is_running());
}

TEST_F(HttpRequestSendActionTest, RequestThatCannotStartFiresOnErrorAtOnce) {
  this->http_.refuse = true;
  this->trigger_.trigger();
  EXPECT_EQ(this->errors_, 1);
  EXPECT_EQ(this->responses_, 0);
  EXPECT_EQ(this->next_count_, 1);
  EXPECT_FALSE(this->automation_.is_running());
}

TEST_F(HttpRequestSendActionTest, FailedRequestFiresOnError) {
  this->trigger_.trigger();
  this->http_.containers[0]->result = HttpRequestProgress::HTTP_REQUEST_PROGRESS_FAILED;
  this->run_until_idle_();
  EXPECT_EQ(this->errors_, 1);
  EXPECT_EQ(this->responses_, 0);
  EXPECT_EQ(this->next_count_, 1);
  EXPECT_EQ(this->http_.containers[0]->ends, 1);
}

TEST_F(HttpRequestSendActionTest, SecondTriggerWaitsForTheFirstRequest) {
  this->trigger_.trigger();
  this->trigger_.trigger();
  EXPECT_EQ(this->http_.begins, 1);

  this->loop_();
  this->loop_();
  EXPECT_EQ(this->http_.begins, 1);

  // The first finishes, and the second starts on the next pass
  this->loop_();
  EXPECT_EQ(this->responses_, 1);
  EXPECT_EQ(this->http_.begins, 1);
  this->loop_();
  EXPECT_EQ(this->http_.begins, 2);

  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 2);
  EXPECT_EQ(this->next_count_, 2);
}

TEST_F(HttpRequestSendActionTest, TriggersBeyondTheQueueAreDropped) {
  for (int i = 0; i != 7; i++)
    this->trigger_.trigger();
  // One running, four waiting, two dropped with on_error
  EXPECT_EQ(this->http_.begins, 1);
  EXPECT_EQ(this->errors_, 2);
  EXPECT_EQ(this->next_count_, 2);

  this->run_until_idle_();
  EXPECT_EQ(this->http_.begins, 5);
  EXPECT_EQ(this->responses_, 5);
  EXPECT_EQ(this->next_count_, 7);
}

TEST_F(HttpRequestSendActionTest, WaitingRequestThatCannotStartFiresOnError) {
  this->trigger_.trigger();
  this->trigger_.trigger();
  this->http_.refuse = true;
  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 1);
  EXPECT_EQ(this->errors_, 1);
  EXPECT_EQ(this->next_count_, 2);
}

TEST_F(HttpRequestSendActionTest, StopEndsRequestsWithoutTriggers) {
  this->trigger_.trigger();
  this->trigger_.trigger();
  this->automation_.stop();
  EXPECT_FALSE(this->automation_.is_running());
  EXPECT_EQ(this->http_.containers[0]->ends, 1);

  this->loop_();
  this->loop_();
  this->loop_();
  EXPECT_EQ(this->http_.begins, 1);
  EXPECT_EQ(this->responses_, 0);
  EXPECT_EQ(this->errors_, 0);
  EXPECT_EQ(this->next_count_, 0);

  // The action is usable again after a stop
  this->trigger_.trigger();
  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 1);
  EXPECT_EQ(this->next_count_, 1);
}

TEST_F(HttpRequestSendActionTest, StopFromOnResponseDropsTheRest) {
  results().after_response = [this]() { this->automation_.stop(); };
  this->trigger_.trigger();
  this->trigger_.trigger();
  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 1);
  EXPECT_EQ(this->http_.begins, 1);
  EXPECT_EQ(this->next_count_, 0);
  EXPECT_FALSE(this->automation_.is_running());
}

// A script in mode restart that executes itself from on_response
TEST_F(HttpRequestSendActionTest, RestartFromOnResponseContinuesOnlyTheNewRun) {
  int restarts = 0;
  results().after_response = [this, &restarts]() {
    if (restarts++ == 0) {
      this->automation_.stop();
      this->trigger_.trigger();
    }
  };
  this->trigger_.trigger();
  this->loop_();
  this->loop_();
  this->loop_();
  EXPECT_EQ(this->http_.begins, 2);
  EXPECT_EQ(this->http_.containers[0]->ends, 1);
  EXPECT_EQ(this->next_count_, 0);
  EXPECT_TRUE(this->automation_.is_running());

  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 2);
  EXPECT_EQ(this->next_count_, 1);
  EXPECT_FALSE(this->automation_.is_running());
}

TEST_F(HttpRequestSendActionTest, RestartFromOnErrorContinuesOnlyTheNewRun) {
  results().after_error = [this]() {
    if (this->http_.refuse) {
      this->http_.refuse = false;
      this->automation_.stop();
      this->trigger_.trigger();
    }
  };
  this->http_.refuse = true;
  this->trigger_.trigger();
  EXPECT_EQ(this->errors_, 1);
  EXPECT_EQ(this->http_.begins, 2);
  EXPECT_EQ(this->next_count_, 0);
  EXPECT_TRUE(this->automation_.is_running());

  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 1);
  EXPECT_EQ(this->next_count_, 1);
  EXPECT_FALSE(this->automation_.is_running());
}

TEST_F(HttpRequestSendActionTest, TriggerFromOnResponseStartsAtOnce) {
  int retriggers = 0;
  results().after_response = [this, &retriggers]() {
    if (retriggers++ == 0)
      this->trigger_.trigger();
  };
  this->trigger_.trigger();
  this->loop_();
  this->loop_();
  this->loop_();
  EXPECT_EQ(this->http_.begins, 2);

  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 2);
  EXPECT_EQ(this->next_count_, 2);
}

TEST_F(HttpRequestSendActionTest, CapturedBodyIsReadAcrossPasses) {
  this->capture_response_();
  this->http_.pending_polls = 0;
  this->http_.response_body = std::string(900, 'a');
  this->trigger_.trigger();
  this->http_.containers[0]->chunk = 100;
  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 1);
  EXPECT_EQ(this->body_, std::string(900, 'a'));
  EXPECT_TRUE(results().c_str_terminated);
  EXPECT_EQ(this->next_count_, 1);
}

// An automation that defers keeps a copy of the body, so the receive buffer must be gone by then
TEST_F(HttpRequestSendActionTest, CopiedBodyFreesTheBufferBeforeTheCallback) {
  this->action_.set_capture_response([]() { return true; });
  this->action_.set_on_response_with_body_copy(store_body_copy);
  results().http = &this->http_;
  this->http_.response_body = std::string(900, 'c');
  this->trigger_.trigger();
  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 1);
  EXPECT_EQ(this->body_, std::string(900, 'c'));
  EXPECT_TRUE(results().buffer_freed);
  EXPECT_EQ(this->next_count_, 1);
}

TEST_F(HttpRequestSendActionTest, CapturedBodyStopsAtTheBufferSize) {
  this->capture_response_();
  this->action_.set_max_response_buffer_size(300);
  this->http_.response_body = std::string(1000, 'b');
  this->trigger_.trigger();
  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 1);
  EXPECT_EQ(this->body_, std::string(300, 'b'));
  EXPECT_TRUE(results().c_str_terminated);
}

TEST_F(HttpRequestSendActionTest, BufferIsNoLargerThanTheResponse) {
  this->capture_response_();
  this->action_.set_max_response_buffer_size(8000);
  this->http_.pending_polls = 0;
  this->http_.response_body = std::string(300, 'd');
  this->trigger_.trigger();
  this->http_.containers[0]->stall = true;
  this->loop_();
  EXPECT_EQ(this->http_.request()->buf_size, 300);
  this->http_.containers[0]->stall = false;
  this->run_until_idle_();
  EXPECT_EQ(this->body_, std::string(300, 'd'));
  EXPECT_TRUE(results().c_str_terminated);
}

TEST_F(HttpRequestSendActionTest, ResponseWithoutABodyNeedsNoBuffer) {
  this->capture_response_();
  // Could not be allocated
  this->action_.set_max_response_buffer_size(SIZE_MAX - 1);
  this->body_ = "not set";
  this->trigger_.trigger();
  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 1);
  EXPECT_EQ(this->errors_, 0);
  EXPECT_EQ(this->body_, "");
  EXPECT_TRUE(results().c_str_terminated);
}

TEST_F(HttpRequestSendActionTest, UnknownLengthUsesTheWholeBuffer) {
  this->capture_response_();
  this->http_.pending_polls = 0;
  this->http_.response_body = std::string(300, 'e');
  this->trigger_.trigger();
  auto &container = *this->http_.containers[0];
  container.content_length = 0;
  container.set_chunked(true);
  container.stall = true;
  this->loop_();
  EXPECT_EQ(this->http_.request()->buf_size, 1024);
  container.stall = false;
  this->loop_();
  // The last chunk has arrived
  container.set_chunked(false);
  this->run_until_idle_();
  EXPECT_EQ(this->body_, std::string(300, 'e'));
}

TEST_F(HttpRequestSendActionTest, ReceivedButUnreadBodyIsKept) {
  this->capture_response_();
  this->http_.pending_polls = 0;
  this->http_.response_body = std::string(300, 'f');
  this->trigger_.trigger();
  auto &container = *this->http_.containers[0];
  container.content_length = 0;
  container.set_chunked(true);
  container.received = true;
  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 1);
  EXPECT_EQ(this->body_, std::string(300, 'f'));
}

TEST_F(HttpRequestSendActionTest, StalledBodyEndsAtTheTimeout) {
  this->capture_response_();
  this->action_.set_timeout([]() -> uint32_t { return 20; });
  this->http_.response_body = std::string(1000, 'c');
  this->trigger_.trigger();
  this->http_.containers[0]->stall = true;
  this->loop_();
  this->loop_();
  this->loop_();
  EXPECT_TRUE(this->automation_.is_running());

  delay(30);
  this->loop_();
  EXPECT_FALSE(this->automation_.is_running());
  EXPECT_EQ(this->responses_, 1);
  EXPECT_TRUE(this->body_.empty());
}

// A url lambda that stops the action while the request is being started
TEST_F(HttpRequestSendActionTest, StopFromLambdaWhileStartingEndsTheRequest) {
  this->action_.set_url([]() -> std::string { return url_that_can_stop(); });
  url_stop().stop_at_call = 1;
  this->trigger_.trigger();
  EXPECT_FALSE(this->automation_.is_running());
  ASSERT_EQ(this->http_.begins, 1);
  EXPECT_EQ(this->http_.containers[0]->ends, 1);
  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 0);
  EXPECT_EQ(this->errors_, 0);
  EXPECT_EQ(this->next_count_, 0);

  this->trigger_.trigger();
  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 1);
  EXPECT_EQ(this->next_count_, 1);
}

TEST_F(HttpRequestSendActionTest, StopFromLambdaOfAWaitingRequestEndsIt) {
  this->action_.set_url([]() -> std::string { return url_that_can_stop(); });
  url_stop().stop_at_call = 2;
  this->trigger_.trigger();
  this->trigger_.trigger();
  this->run_until_idle_();
  EXPECT_FALSE(this->automation_.is_running());
  ASSERT_EQ(this->http_.begins, 2);
  EXPECT_EQ(this->http_.containers[1]->polls, 0);
  EXPECT_EQ(this->http_.containers[1]->ends, 1);
  EXPECT_EQ(this->responses_, 1);
  EXPECT_EQ(this->next_count_, 1);

  // The slot counts survived the stop, so a new trigger starts at once
  this->trigger_.trigger();
  EXPECT_EQ(this->http_.begins, 3);
  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 2);
  EXPECT_EQ(this->next_count_, 2);
}

TEST_F(HttpRequestSendActionTest, ReadErrorKeepsTheBodyReadSoFar) {
  this->capture_response_();
  this->http_.response_body = std::string(800, 'd');
  this->trigger_.trigger();
  this->http_.containers[0]->chunk = 100;
  this->http_.containers[0]->fail_at = 300;
  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 1);
  EXPECT_EQ(this->errors_, 0);
  EXPECT_EQ(this->body_, std::string(300, 'd'));
  EXPECT_TRUE(results().c_str_terminated);
  EXPECT_EQ(this->next_count_, 1);
}

TEST_F(HttpRequestSendActionTest, BufferThatCannotBeAllocatedFiresOnError) {
  this->capture_response_();
  this->action_.set_max_response_buffer_size(SIZE_MAX - 1);
  this->http_.response_body = "unread";
  this->body_ = "not set";
  this->trigger_.trigger();
  // An unknown length leaves the buffer at its full size
  this->http_.containers[0]->content_length = SIZE_MAX;
  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 0);
  EXPECT_EQ(this->errors_, 1);
  EXPECT_EQ(this->body_, "not set");
  EXPECT_EQ(this->next_count_, 1);
}

// A forced reboot calls only on_shutdown(), which finishes the requests in progress
TEST_F(HttpRequestSendActionTest, ShutdownFinishesTheRequestInProgress) {
  this->trigger_.trigger();
  this->trigger_.trigger();
  EXPECT_EQ(this->responses_, 0);
  this->http_.on_shutdown();
  EXPECT_EQ(this->responses_, 2);
  EXPECT_EQ(this->next_count_, 2);
  EXPECT_FALSE(this->automation_.is_running());
}

// An on_shutdown automation that runs after the component's on_shutdown()
TEST_F(HttpRequestSendActionTest, RequestAfterShutdownFinishesAtOnce) {
  this->http_.on_shutdown();
  this->trigger_.trigger();
  EXPECT_EQ(this->responses_, 1);
  EXPECT_EQ(this->next_count_, 1);
  EXPECT_FALSE(this->automation_.is_running());
}

TEST_F(HttpRequestSendActionTest, BodyTimeoutStartsAfterABlockingPoll) {
  this->capture_response_();
  this->action_.set_timeout([]() -> uint32_t { return 20; });
  this->http_.pending_polls = 0;
  this->http_.poll_delay_ms = 30;
  this->http_.response_body = std::string(100, 'e');
  this->trigger_.trigger();
  this->http_.containers[0]->stall = true;
  this->loop_();
  EXPECT_TRUE(this->automation_.is_running());

  this->http_.containers[0]->stall = false;
  this->run_until_idle_();
  EXPECT_EQ(this->body_, std::string(100, 'e'));
}

TEST_F(HttpRequestSendActionTest, DurationCoversTheWholeBody) {
  this->capture_response_();
  this->http_.pending_polls = 0;
  this->http_.response_body = std::string(100, 'f');
  this->trigger_.trigger();
  auto container = this->http_.containers[0];
  container->duration_ms = 1;
  container->stall = true;
  this->loop_();
  delay(30);
  container->stall = false;
  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 1);
  EXPECT_GE(container->duration_ms, 30u);
}

// The limit is per http_request component, so that one client is held at a time
TEST_F(HttpRequestSendActionTest, TwoActionsTakeTurns) {
  HttpRequestSendAction<> other{&this->http_};
  other.set_url([]() -> std::string { return "http://example.invalid/other"; });
  other.set_method([]() -> const char * { return "GET"; });
  int other_next = 0;
  CountAction count_other{&other_next};
  Trigger<> other_trigger;
  Automation<> other_automation{&other_trigger};
  other_automation.add_actions({&other, &count_other});

  this->trigger_.trigger();
  other_trigger.trigger();
  EXPECT_EQ(this->http_.begins, 1);
  this->loop_();
  this->loop_();
  this->loop_();
  EXPECT_EQ(this->next_count_, 1);
  EXPECT_EQ(other_next, 0);
  EXPECT_EQ(this->http_.begins, 1);

  for (int i = 0; i != 10 && other_automation.is_running(); i++)
    this->loop_();
  EXPECT_EQ(this->http_.begins, 2);
  EXPECT_EQ(other_next, 1);
}

// Stopping one action leaves the requests of another alone
TEST_F(HttpRequestSendActionTest, StopEndsOnlyThatActionsRequests) {
  HttpRequestSendAction<> other{&this->http_};
  other.set_url([]() -> std::string { return "http://example.invalid/other"; });
  other.set_method([]() -> const char * { return "GET"; });
  int other_next = 0;
  CountAction count_other{&other_next};
  Trigger<> other_trigger;
  Automation<> other_automation{&other_trigger};
  other_automation.add_actions({&other, &count_other});

  other_trigger.trigger();
  this->trigger_.trigger();
  this->automation_.stop();
  for (int i = 0; i != 10 && other_automation.is_running(); i++)
    this->loop_();
  EXPECT_EQ(other_next, 1);
  EXPECT_EQ(this->next_count_, 0);
  EXPECT_EQ(this->http_.begins, 1);
}

// A safe shutdown drops the requests already made, so they do not hold up the reboot,
// and still sends the ones that on_shutdown automations make
TEST_F(HttpRequestSendActionTest, SafeShutdownSendsOnlyTheShutdownRequests) {
  this->trigger_.trigger();
  this->trigger_.trigger();
  this->http_.on_safe_shutdown();
  EXPECT_EQ(this->http_.containers[0]->ends, 1);
  EXPECT_EQ(this->responses_, 0);
  EXPECT_EQ(this->errors_, 0);
  // Stopped like script.stop, so a mode single script could run it again from on_shutdown
  EXPECT_FALSE(this->automation_.is_running());

  this->trigger_.trigger();
  EXPECT_EQ(this->responses_, 1);
  this->http_.on_shutdown();
  EXPECT_EQ(this->http_.begins, 2);
  EXPECT_EQ(this->responses_, 1);
  EXPECT_EQ(this->next_count_, 1);
}

TEST_F(HttpRequestSendActionTest, MaxConcurrentRequestsRunTogether) {
  this->http_.set_max_concurrent_requests(2);
  this->trigger_.trigger();
  this->trigger_.trigger();
  this->trigger_.trigger();
  EXPECT_EQ(this->http_.begins, 2);

  // Both finish on the third pass; the third request takes a free slot on the next
  this->loop_();
  this->loop_();
  this->loop_();
  EXPECT_EQ(this->responses_, 2);
  EXPECT_EQ(this->http_.begins, 2);
  this->loop_();
  EXPECT_EQ(this->http_.begins, 3);

  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 3);
  EXPECT_EQ(this->next_count_, 3);
}

TEST_F(HttpRequestSendActionTest, MaxConcurrentRequestsKeepsTheQueueLimit) {
  this->http_.set_max_concurrent_requests(2);
  for (int i = 0; i != 8; i++)
    this->trigger_.trigger();
  // Two running, four waiting, two dropped
  EXPECT_EQ(this->http_.begins, 2);
  EXPECT_EQ(this->errors_, 2);
  this->run_until_idle_();
  EXPECT_EQ(this->responses_, 6);
  EXPECT_EQ(this->next_count_, 8);
}

// NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks) false positive with ArduinoJson
// An action that posts to a URL built from the first argument, as the reference arg tests check it after the JSON
template<typename... Ts> struct JsonActionHarness {
  FakeHttpRequest http;
  HttpRequestSendAction<Ts...> action{&http};
  Trigger<Ts...> trigger;
  Automation<Ts...> automation{&trigger};

  explicit JsonActionHarness(std::string (*url)(Ts...)) {
    this->action.set_url(url);
    this->action.set_method([](Ts...) -> const char * { return "POST"; });
    this->automation.add_action(&this->action);
  }
  // Raw storage that outlives the action, which constructs and destroys the entries itself
  template<size_t N> void json_storage() {
    using Entry = typename HttpRequestSendAction<Ts...>::JsonEntry;
    alignas(Entry) static unsigned char raw[sizeof(Entry) * N];
    this->action.set_json_storage(std::span<Entry>(reinterpret_cast<Entry *>(raw), N));
  }
};

static std::string arg_url(std::string &s) { return "http://example.invalid/" + s; }

TEST_F(HttpRequestSendActionTest, JsonEntriesBuildTheBody) {
  using Entry = HttpRequestSendAction<>::JsonEntry;
  alignas(Entry) static unsigned char raw[sizeof(Entry) * 2];
  this->action_.set_json_storage(std::span<Entry>(reinterpret_cast<Entry *>(raw), 2));
  this->action_.add_json("key", std::string("value"));
  this->action_.add_json("dynamic", []() -> std::string { return "x"; });
  this->trigger_.trigger();
  EXPECT_EQ(this->http_.request_body, R"({"key":"value","dynamic":"x"})");
}

// The lambda gets the trigger's arguments, by value and by const reference
TEST(HttpRequestSendActionJson, JsonLambdaGetsTheTriggerArgs) {
  JsonActionHarness<int, const std::string &> h{
      [](int, const std::string &) -> std::string { return "http://example.invalid/"; }};
  h.action.set_json([](int x, const std::string &s, JsonObject root) {
    root["x"] = x;
    root["s"] = s;
  });
  h.trigger.trigger(7, std::string("a"));
  EXPECT_EQ(h.http.request_body, R"({"x":7,"s":"a"})");
}

// The JSON gets copies of mutable reference args, so changing one does not change the URL read after it
TEST(HttpRequestSendActionJson, JsonLambdaDoesNotChangeReferenceArgs) {
  JsonActionHarness<std::string &> h{arg_url};
  h.action.set_json([](std::string &s, JsonObject root) {
    s += '!';
    root["s"] = s;
  });
  std::string arg = "a";
  h.trigger.trigger(arg);
  EXPECT_EQ(h.http.request_body, R"({"s":"a!"})");
  EXPECT_EQ(h.http.request_url, "http://example.invalid/a");
}

TEST(HttpRequestSendActionJson, JsonEntryDoesNotChangeReferenceArgs) {
  JsonActionHarness<std::string &> h{arg_url};
  h.json_storage<1>();
  h.action.add_json("s", [](std::string &s) -> std::string {
    s += '!';
    return s;
  });
  std::string arg = "a";
  h.trigger.trigger(arg);
  EXPECT_EQ(h.http.request_body, R"({"s":"a!"})");
  EXPECT_EQ(h.http.request_url, "http://example.invalid/a");
}

// A string linked from a reference arg, not copied into the document, stays alive until the body is serialized;
// the host build's address sanitizer catches it otherwise
TEST(HttpRequestSendActionJson, LinkedReferenceArgLivesThroughSerialize) {
  JsonActionHarness<std::string &> h{[](std::string &) -> std::string { return "http://example.invalid/"; }};
  h.action.set_json([](std::string &s, JsonObject root) { root["s"] = JsonString(s.c_str(), s.size(), true); });
  std::string arg(64, 'a');  // longer than the small string buffer, so the copy is on the heap
  h.trigger.trigger(arg);
  EXPECT_EQ(h.http.request_body, R"({"s":")" + arg + R"("})");
}

// NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)

}  // namespace esphome::http_request::testing
