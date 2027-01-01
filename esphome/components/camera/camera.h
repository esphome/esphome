#pragma once

#include <atomic>
#include <memory>

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"

namespace esphome::camera {

/** Different sources for filtering.
 *  IDLE: Camera requests to send an image to the API.
 *  API_REQUESTER: API requests a new image.
 *  WEB_REQUESTER: ESP32 web server request an image. Ignored by API.
 *  RTSP_REQUESTER: RTSP server requests a stream of images. Ignored by API and web server.
 *  COMPONENT_REQUESTER: an in-tree consumer such as camera_image requested the
 *  frame for itself. Ignored by API, web server and RTSP server.
 */
enum CameraRequester : uint8_t { IDLE, API_REQUESTER, WEB_REQUESTER, RTSP_REQUESTER, COMPONENT_REQUESTER };

/// Enumeration of different pixel formats.
enum PixelFormat : uint8_t {
  PIXEL_FORMAT_GRAYSCALE = 0,  ///< 8-bit grayscale.
  PIXEL_FORMAT_RGB565,         ///< 16-bit RGB (5-6-5), big-endian bytes.
  PIXEL_FORMAT_BGR888,         ///< RGB pixel data in 8-bit format, stored as B, G, R (1 byte each).
  PIXEL_FORMAT_RGB888,         ///< RGB pixel data in 8-bit format, stored as R, G, B (1 byte each).
  PIXEL_FORMAT_CBYCRY,         ///< Packed YUV 4:2:2, 4 bytes Cb, Y, Cr, Y for each 2 pixels.
};

/// Returns string name for a given PixelFormat.
inline const char *to_string(PixelFormat format) {
  switch (format) {
    case PIXEL_FORMAT_GRAYSCALE:
      return "PIXEL_FORMAT_GRAYSCALE";
    case PIXEL_FORMAT_RGB565:
      return "PIXEL_FORMAT_RGB565";
    case PIXEL_FORMAT_BGR888:
      return "PIXEL_FORMAT_BGR888";
    case PIXEL_FORMAT_RGB888:
      return "PIXEL_FORMAT_RGB888";
    case PIXEL_FORMAT_CBYCRY:
      return "PIXEL_FORMAT_CBYCRY";
  }
  return "PIXEL_FORMAT_UNKNOWN";
}

// Forward declaration
class CameraImage;

/** Listener interface for camera events.
 *
 * Components can implement this interface to receive camera notifications
 * (new images, stream start/stop) without the overhead of std::function callbacks.
 */
class CameraListener {
 public:
  virtual void on_camera_image(const std::shared_ptr<CameraImage> &image) {}
  virtual void on_stream_start() {}
  virtual void on_stream_stop() {}
};

/** Abstract camera image base class.
 *  Encapsulates the JPEG encoded data and it is shared among
 *  all connected clients.
 */
class CameraImage {
 public:
  virtual uint8_t *get_data_buffer() = 0;
  virtual size_t get_data_length() = 0;
  virtual bool was_requested_by(CameraRequester requester) const = 0;
  virtual ~CameraImage() {}
};

/// A camera image that records which requesters asked for it.
class RequestedImage : public CameraImage {
 public:
  bool was_requested_by(CameraRequester requester) const override {
    return (this->requesters_ & (1U << requester)) != 0;
  }

 protected:
  RequestedImage() = default;
  explicit RequestedImage(uint8_t requesters) : requesters_(requesters) {}
  uint8_t requesters_{0};
};

/** Abstract image reader base class.
 *  Keeps track of the data offset of the camera image and
 *  how many bytes are remaining to read. When the image
 *  is returned, the shared_ptr is reset and the camera can
 *  reuse the memory of the camera image.
 */
class CameraImageReader {
 public:
  virtual void set_image(std::shared_ptr<CameraImage> image) = 0;
  virtual size_t available() const = 0;
  virtual uint8_t *peek_data_buffer() = 0;
  virtual void consume_data(size_t consumed) = 0;
  virtual void return_image() = 0;
  virtual ~CameraImageReader() {}
};

/// Reads an image whose data is one buffer.
class SharedImageReader final : public CameraImageReader {
 public:
  void set_image(std::shared_ptr<CameraImage> image) override;
  size_t available() const override;
  uint8_t *peek_data_buffer() override;
  void consume_data(size_t consumed) override;
  void return_image() override;

 protected:
  std::shared_ptr<CameraImage> image_;
  size_t offset_{0};
};

/// Specification of a captured camera image.
/// This struct defines the format and size details for images captured
/// or processed by a camera component.
struct CameraImageSpec {
  uint16_t width;
  uint16_t height;
  PixelFormat format;
  size_t bytes_per_pixel() {
    switch (format) {
      case PIXEL_FORMAT_GRAYSCALE:
        return 1;
      case PIXEL_FORMAT_RGB565:
      case PIXEL_FORMAT_CBYCRY:
        return 2;
      case PIXEL_FORMAT_BGR888:
      case PIXEL_FORMAT_RGB888:
        return 3;
    }

    return 1;
  }
  size_t bytes_per_row() { return bytes_per_pixel() * width; }
  size_t bytes_per_image() { return bytes_per_pixel() * width * height; }
};

/** Abstract camera base class. Collaborates with API.
 *  1) API server starts and registers as a listener (add_listener)
 *     to receive new images from the camera.
 *  2) API connection creates an image reader (create_image_reader) when it receives
 *     the first image it will send.
 *  3) API connection receives protobuf CameraImageRequest and calls request_image.
 *  3.a) API connection receives protobuf CameraImageRequest and calls start_stream.
 *  4) Camera implementation provides JPEG data in the CameraImage and notifies listeners.
 *  5) API connection sets the image in the image reader.
 *  6) API connection consumes data from the image reader and returns the image when finished.
 *  7.a) Camera captures a new image and continues with 4) until start_stream is called.
 */
class Camera : public EntityBase, public Component {
 public:
  Camera();
  /// Add a listener to receive camera events
  virtual void add_listener(CameraListener *listener) = 0;
#ifdef ESPHOME_CAMERA_IMAGE_CALLBACK_COUNT
  /// Call `callback` on the main loop with every new image; its to_code calls camera.request_image_listener().
  template<typename F> void add_image_callback(F &&callback) { this->image_callbacks_.add(std::forward<F>(callback)); }
#endif
  /// Returns a new camera image reader that keeps track of the JPEG data in the camera image.
  virtual CameraImageReader *create_image_reader() = 0;
  // Connection, camera or web server requests one new JPEG image.
  virtual void request_image(CameraRequester requester) = 0;
  // Connection, camera or web server requests a stream of images.
  virtual void start_stream(CameraRequester requester) = 0;
  // Connection or web server stops the previously started stream.
  virtual void stop_stream(CameraRequester requester) = 0;
  virtual ~Camera() {}
  /// The singleton instance of the camera implementation.
  static Camera *instance();

 protected:
  /// Camera implementations call this on the main loop for every image they deliver.
  void call_image_callbacks_(const std::shared_ptr<CameraImage> &image) {
#ifdef ESPHOME_CAMERA_IMAGE_CALLBACK_COUNT
    this->image_callbacks_.call(image);
#endif
  }
#ifdef ESPHOME_CAMERA_IMAGE_CALLBACK_COUNT
  StaticCallbackManager<ESPHOME_CAMERA_IMAGE_CALLBACK_COUNT, void(const std::shared_ptr<CameraImage> &)>
      image_callbacks_;
#endif
  // NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
  static Camera *global_camera;
};

/** A camera that keeps the listeners and who asked for images.
 *  request_image() and start_stream() may be called from other tasks; they wake the main loop. The listeners hear of
 *  a stream starting or stopping on the main loop.
 */
class RequestTrackingCamera : public Camera {
 public:
  void add_listener(CameraListener *listener) override;
  CameraImageReader *create_image_reader() override { return new SharedImageReader(); }  // NOLINT
  void request_image(CameraRequester requester) override;
  void start_stream(CameraRequester requester) override;
  void stop_stream(CameraRequester requester) override;

 protected:
  /// @param idle_update_interval How often to ask for an image while nobody does, in ms; 0 for never.
  explicit RequestTrackingCamera(uint32_t idle_update_interval) : idle_update_interval_(idle_update_interval) {}
  /// Call from setup(): starts the idle requests.
  void setup_idle_requests_();
  bool has_requested_image_() const { return this->single_requesters_ != 0 || this->stream_requesters_ != 0; }
  void publish_image_(const std::shared_ptr<CameraImage> &image) {
    for (uint8_t i = 0; i < this->listener_count_; i++)
      this->listeners_[i]->on_camera_image(image);
    this->call_image_callbacks_(image);
  }
  /// Called on the main loop after the listeners heard that a stream started or stopped.
  virtual void on_stream_change(bool started) {}

  /// Main loop: records who the frame about to be asked for is for.
  void take_requests_() {
    this->pending_single_requesters_ = this->single_requesters_.exchange(0);
    this->pending_requesters_ = this->pending_single_requesters_ | this->stream_requesters_.load();
  }
  /// Main loop: the frame asked for arrived; returns who it is for.
  uint8_t complete_request_() {
    const uint8_t requesters = this->pending_requesters_;
    this->pending_requesters_ = 0;
    this->pending_single_requesters_ = 0;
    return requesters;
  }
  /// Main loop: the frame asked for will not come. The single images go to the next frame, also for a requester
  /// that streams too; streams ask again by themselves.
  void cancel_request_() {
    this->single_requesters_ |= this->pending_single_requesters_;
    this->pending_requesters_ = 0;
    this->pending_single_requesters_ = 0;
  }

  CameraListener **listeners_{nullptr};
  uint32_t idle_update_interval_;
  std::atomic<uint8_t> single_requesters_{0};
  std::atomic<uint8_t> stream_requesters_{0};
  uint8_t listener_count_{0};
  /// Who the frame asked for is for, and which of them asked for a single image
  uint8_t pending_requesters_{0};
  uint8_t pending_single_requesters_{0};
};

}  // namespace esphome::camera
