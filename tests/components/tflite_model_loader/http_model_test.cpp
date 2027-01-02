#ifdef USE_HOST
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#ifndef USE_TFLITE_MODEL_DOWNLOAD
#define USE_TFLITE_MODEL_DOWNLOAD
#endif
// NOLINTNEXTLINE(bugprone-suspicious-include): exercise the production loader on the host.
#include "esphome/components/tflite_model_loader/http_model.cpp"

namespace esphome::tflite_model_loader::testing {

static constexpr const char *URL = "http://example.com/model.tflite";

/// Serves a body in small pieces, as a network does.
class FakeResponse final : public http_request::HttpContainer {
 public:
  int read(uint8_t *buf, size_t max_len) override {
    if (this->bytes_read_ == this->body.size())
      return this->at_end;
    const size_t len = std::min({max_len, size_t{1000}, this->body.size() - this->bytes_read_});
    std::memcpy(buf, this->body.data() + this->bytes_read_, len);
    this->bytes_read_ += len;
    return static_cast<int>(len);
  }
  void end() override { this->ends++; }

  std::vector<uint8_t> body;
  int at_end{http_request::HTTP_ERROR_CONNECTION_CLOSED};  // what read() returns after the body
  int ends{0};
};

class FakeClient final : public http_request::HttpRequestComponent {
 public:
  std::shared_ptr<FakeResponse> response;  // nullptr: the server cannot be reached
  std::string url;

 protected:
  std::shared_ptr<http_request::HttpContainer> perform(const char *url, const char * /*method*/,
                                                       const std::string & /*body*/,
                                                       const std::vector<http_request::Header> & /*request_headers*/,
                                                       const std::vector<std::string> & /*collect_headers*/,
                                                       uint32_t /*timeout_ms*/) override {
    this->url = url;
    return this->response;
  }
};

class HttpModelTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->client.set_timeout(20);
    this->respond(10000);
  }
  void respond(size_t size) {
    this->client.response = std::make_shared<FakeResponse>();
    this->client.response->status_code = http_request::HTTP_STATUS_OK;
    this->client.response->content_length = size;
    this->client.response->body.resize(size);
    for (size_t i = 0; i < size; i++)
      this->client.response->body[i] = static_cast<uint8_t>(i * 31 + (i >> 8));
  }
  /// The download fails, closes the connection and keeps nothing.
  void expect_failure() {
    EXPECT_FALSE(this->model.download(&this->client, URL));
    EXPECT_EQ(this->model.data(), nullptr);
    EXPECT_EQ(this->model.size(), 0u);
    if (this->client.response != nullptr) {
      EXPECT_EQ(this->client.response->ends, 1);
    }
  }

  FakeClient client;
  HttpModel model;
};

TEST_F(HttpModelTest, ReadsAnAlignedCopyOfTheResponse) {
  ASSERT_TRUE(this->model.download(&this->client, URL));
  EXPECT_EQ(this->client.url, URL);
  ASSERT_EQ(this->model.size(), 10000u);
  EXPECT_EQ(reinterpret_cast<uintptr_t>(this->model.data()) % 16, 0u);
  EXPECT_EQ(std::memcmp(this->model.data(), this->client.response->body.data(), 10000), 0);
  EXPECT_EQ(this->client.response->ends, 1);
  this->model.reset();
  EXPECT_EQ(this->model.data(), nullptr);
  EXPECT_EQ(this->model.size(), 0u);
}

TEST_F(HttpModelTest, SizesTheBufferFromEachResponse) {
  ASSERT_TRUE(this->model.download(&this->client, URL));
  this->respond(123);
  ASSERT_TRUE(this->model.download(&this->client, URL));
  EXPECT_EQ(this->model.size(), 123u);
  EXPECT_EQ(std::memcmp(this->model.data(), this->client.response->body.data(), 123), 0);
}

TEST_F(HttpModelTest, DropsAnEarlierModelWhenTheServerCannotBeReached) {
  ASSERT_TRUE(this->model.download(&this->client, URL));
  this->client.response = nullptr;
  this->expect_failure();
}

TEST_F(HttpModelTest, RejectsAnErrorPage) {
  this->client.response->status_code = 404;
  this->expect_failure();
}

TEST_F(HttpModelTest, RejectsAResponseWithoutALength) {
  this->client.response->content_length = 0;
  this->expect_failure();
}

TEST_F(HttpModelTest, RejectsATruncatedResponse) {
  this->client.response->body.resize(4000);
  this->expect_failure();
}

TEST_F(HttpModelTest, GivesUpOnAServerThatStopsSending) {
  this->client.response->body.resize(4000);
  this->client.response->at_end = 0;  // no data yet
  this->expect_failure();
}

TEST_F(HttpModelTest, RejectsALengthThatOverflowsTheAlignedSize) {
  this->client.response->content_length = SIZE_MAX - 5;
  this->expect_failure();
}

}  // namespace esphome::tflite_model_loader::testing
#endif  // USE_HOST
