#include <gtest/gtest.h>

#include <memory>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"

#ifdef USE_CAMERA
#include "esphome/components/camera/camera.h"

namespace esphome::camera::testing {

class TestImage : public RequestedImage {
 public:
  explicit TestImage(uint8_t requesters) : RequestedImage(requesters) {}
  uint8_t *get_data_buffer() override { return this->data_; }
  size_t get_data_length() override { return sizeof(this->data_); }

 protected:
  uint8_t data_[4]{1, 2, 3, 4};
};

class TestCamera : public RequestTrackingCamera {
 public:
  explicit TestCamera(uint32_t idle_update_interval) : RequestTrackingCamera(idle_update_interval) {}
  /// The process keeps one camera instance; other tests rely on theirs
  static Camera *swap_global(Camera *camera) {
    Camera *old = global_camera;
    global_camera = camera;
    return old;
  }

  using RequestTrackingCamera::cancel_request_;
  using RequestTrackingCamera::complete_request_;
  using RequestTrackingCamera::has_requested_image_;
  using RequestTrackingCamera::publish_image_;
  using RequestTrackingCamera::setup_idle_requests_;
  using RequestTrackingCamera::take_requests_;
  uint8_t single_requesters() const { return this->single_requesters_.load(); }

  int stream_changes{0};
  bool last_started{false};

 protected:
  void on_stream_change(bool started) override {
    this->stream_changes++;
    this->last_started = started;
  }
};

class CountingListener : public CameraListener {
 public:
  void on_camera_image(const std::shared_ptr<CameraImage> &image) override { this->images++; }
  void on_stream_start() override { this->starts++; }
  void on_stream_stop() override { this->stops++; }
  int images{0};
  int starts{0};
  int stops{0};
};

static constexpr uint8_t API_BIT = 1U << API_REQUESTER;
static constexpr uint8_t WEB_BIT = 1U << WEB_REQUESTER;
static constexpr uint8_t IDLE_BIT = 1U << IDLE;
static constexpr uint32_t IDLE_INTERVAL_MS = 1000;

class RequestTrackingCameraTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->camera_ = make_camera(0);
    this->camera_->add_listener(&this->first_);
    this->camera_->add_listener(&this->second_);
  }

  /// Builds a camera while none is installed, so it is not marked failed and its deferred work runs
  static std::unique_ptr<TestCamera> make_camera(uint32_t idle_update_interval) {
    Camera *saved = TestCamera::swap_global(nullptr);
    auto camera = std::make_unique<TestCamera>(idle_update_interval);
    TestCamera::swap_global(saved);
    return camera;
  }

  /// Runs the work the camera deferred to the main loop
  static void run_deferred() {
    App.scheduler.process_to_add();
    App.scheduler.call(millis());
  }

  std::unique_ptr<TestCamera> camera_;
  CountingListener first_;
  CountingListener second_;
};

TEST_F(RequestTrackingCameraTest, SingleRequestIsConsumedByOneFrame) {
  EXPECT_FALSE(this->camera_->has_requested_image_());
  this->camera_->request_image(API_REQUESTER);
  EXPECT_TRUE(this->camera_->has_requested_image_());

  this->camera_->take_requests_();
  EXPECT_FALSE(this->camera_->has_requested_image_());
  EXPECT_EQ(this->camera_->complete_request_(), API_BIT);
  // Nothing left for the next frame
  this->camera_->take_requests_();
  EXPECT_EQ(this->camera_->complete_request_(), 0);
}

TEST_F(RequestTrackingCameraTest, StreamStartAndStopReachListenersOnTheMainLoop) {
  this->camera_->start_stream(WEB_REQUESTER);
  EXPECT_TRUE(this->camera_->has_requested_image_());
  EXPECT_EQ(this->first_.starts, 0);
  run_deferred();
  EXPECT_EQ(this->first_.starts, 1);
  EXPECT_EQ(this->second_.starts, 1);
  EXPECT_EQ(this->camera_->stream_changes, 1);
  EXPECT_TRUE(this->camera_->last_started);

  // A stream asks for every frame
  for (int i = 0; i < 2; i++) {
    this->camera_->take_requests_();
    EXPECT_EQ(this->camera_->complete_request_(), WEB_BIT);
  }

  this->camera_->stop_stream(WEB_REQUESTER);
  EXPECT_FALSE(this->camera_->has_requested_image_());
  run_deferred();
  EXPECT_EQ(this->first_.stops, 1);
  EXPECT_EQ(this->second_.stops, 1);
  EXPECT_EQ(this->camera_->stream_changes, 2);
  EXPECT_FALSE(this->camera_->last_started);
}

TEST_F(RequestTrackingCameraTest, PublishedImageReachesCallbacksAndListeners) {
  int called = 0;
  this->camera_->add_image_callback([&called](const std::shared_ptr<CameraImage> &) { called++; });
  this->camera_->publish_image_(nullptr);
  EXPECT_EQ(called, 1);
  EXPECT_EQ(this->first_.images, 1);
  EXPECT_EQ(this->second_.images, 1);
}

TEST_F(RequestTrackingCameraTest, CancelledSingleRequestGoesToTheNextFrame) {
  this->camera_->request_image(WEB_REQUESTER);
  this->camera_->take_requests_();
  this->camera_->cancel_request_();
  EXPECT_EQ(this->camera_->single_requesters(), WEB_BIT);
  this->camera_->take_requests_();
  EXPECT_EQ(this->camera_->complete_request_(), WEB_BIT);
}

TEST_F(RequestTrackingCameraTest, SingleRequestOfAStreamingRequesterSurvivesACancel) {
  this->camera_->start_stream(API_REQUESTER);
  this->camera_->request_image(API_REQUESTER);
  this->camera_->take_requests_();
  // The camera went away before the frame came, and the stream stops before it is back
  this->camera_->cancel_request_();
  this->camera_->stop_stream(API_REQUESTER);
  run_deferred();
  EXPECT_EQ(this->camera_->single_requesters(), API_BIT);
  EXPECT_TRUE(this->camera_->has_requested_image_());
}

TEST_F(RequestTrackingCameraTest, CancelledStreamFrameAsksForNoSingleImage) {
  this->camera_->start_stream(API_REQUESTER);
  this->camera_->take_requests_();
  this->camera_->cancel_request_();
  EXPECT_EQ(this->camera_->single_requesters(), 0);
  this->camera_->stop_stream(API_REQUESTER);
  run_deferred();
}

TEST_F(RequestTrackingCameraTest, StoppingOneStreamKeepsTheOther) {
  this->camera_->start_stream(API_REQUESTER);
  this->camera_->start_stream(WEB_REQUESTER);
  this->camera_->take_requests_();
  EXPECT_EQ(this->camera_->complete_request_(), API_BIT | WEB_BIT);
  this->camera_->stop_stream(API_REQUESTER);
  this->camera_->take_requests_();
  EXPECT_EQ(this->camera_->complete_request_(), WEB_BIT);
  this->camera_->stop_stream(WEB_REQUESTER);
  run_deferred();
}

TEST_F(RequestTrackingCameraTest, RequestDuringACaptureGoesToTheNextFrame) {
  this->camera_->request_image(API_REQUESTER);
  this->camera_->take_requests_();
  this->camera_->request_image(WEB_REQUESTER);
  EXPECT_EQ(this->camera_->complete_request_(), API_BIT);
  EXPECT_TRUE(this->camera_->has_requested_image_());

  this->camera_->take_requests_();
  this->camera_->request_image(API_REQUESTER);
  this->camera_->cancel_request_();
  EXPECT_EQ(this->camera_->single_requesters(), API_BIT | WEB_BIT);
}

TEST_F(RequestTrackingCameraTest, IdleIntervalAsksOnlyWhileNobodyElseDoes) {
  auto camera = make_camera(IDLE_INTERVAL_MS);
  camera->setup_idle_requests_();
  EXPECT_FALSE(camera->has_requested_image_());

  // The interval starts at a random moment within its first half
  App.scheduler.process_to_add();
  delay(IDLE_INTERVAL_MS + 1);
  run_deferred();
  EXPECT_EQ(camera->single_requesters(), IDLE_BIT);

  // No second request while the frame is on its way
  camera->take_requests_();
  delay(IDLE_INTERVAL_MS + 1);
  run_deferred();
  EXPECT_EQ(camera->single_requesters(), 0);
  EXPECT_EQ(camera->complete_request_(), IDLE_BIT);

  // The frames of a stream make an idle request needless
  camera->start_stream(API_REQUESTER);
  delay(IDLE_INTERVAL_MS + 1);
  run_deferred();
  EXPECT_EQ(camera->single_requesters(), 0);
  camera->stop_stream(API_REQUESTER);
  run_deferred();

  // The scheduler drops the interval of a failed component, so nothing is left for later tests
  camera->mark_failed();
  delay(IDLE_INTERVAL_MS + 1);
  run_deferred();
  EXPECT_FALSE(App.scheduler.next_schedule_in(millis()).has_value());
}

TEST_F(RequestTrackingCameraTest, NoIdleRequestsWithAnIntervalOfZero) {
  this->camera_->setup_idle_requests_();
  delay(IDLE_INTERVAL_MS + 1);
  run_deferred();
  EXPECT_FALSE(this->camera_->has_requested_image_());
}

TEST_F(RequestTrackingCameraTest, PublishReachesEveryListener) {
  auto image = std::make_shared<TestImage>(API_BIT | WEB_BIT);
  this->camera_->publish_image_(image);
  EXPECT_EQ(this->first_.images, 1);
  EXPECT_EQ(this->second_.images, 1);
  EXPECT_TRUE(image->was_requested_by(API_REQUESTER));
  EXPECT_TRUE(image->was_requested_by(WEB_REQUESTER));
  EXPECT_FALSE(image->was_requested_by(IDLE));
  EXPECT_FALSE(image->was_requested_by(RTSP_REQUESTER));
}

TEST_F(RequestTrackingCameraTest, ReaderWalksTheImageAndReleasesIt) {
  auto image = std::make_shared<TestImage>(API_BIT);
  std::unique_ptr<CameraImageReader> reader{this->camera_->create_image_reader()};
  EXPECT_EQ(reader->available(), 0U);
  reader->set_image(image);
  EXPECT_EQ(image.use_count(), 2);
  EXPECT_EQ(reader->available(), 4U);
  EXPECT_EQ(*reader->peek_data_buffer(), 1);
  reader->consume_data(3);
  EXPECT_EQ(reader->available(), 1U);
  EXPECT_EQ(*reader->peek_data_buffer(), 4);
  reader->return_image();
  EXPECT_EQ(image.use_count(), 1);
  EXPECT_EQ(reader->available(), 0U);
}

}  // namespace esphome::camera::testing

#endif  // USE_CAMERA
