#include "esphome/core/defines.h"

#include <sdkconfig.h>

#if defined(USE_ESP32_CAMERA_LEGACY_PY260) && defined(CONFIG_MEGA_CCM_SUPPORT)

#include <algorithm>
#include <iterator>
#include <utility>

#include <driver/i2c_master.h>
#include <esp_camera.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

// This internal function in esp32-camera 2.1.7's SCCB backend provides the registered I2C device.
extern "C" i2c_master_dev_handle_t *get_handle_from_address(uint8_t address);

namespace esphome::esp32_camera {
namespace {

ESPHOME_LOG_TAG(TAG, "esp32_camera.py260");
constexpr uint16_t REG_REVISION = 0x0200;
constexpr uint16_t REG_RESET = 0x0102;
constexpr uint16_t REG_PIXEL_FORMAT = 0x0120;
constexpr uint16_t REG_RESOLUTION = 0x0121;
constexpr uint8_t LEGACY_REVISION = 0xff;
constexpr uint8_t JPEG_MODE = 0x01;
constexpr int JPEG_QUALITY_STANDARD = 1;
constexpr int JPEG_QUALITY_LOW = 2;
constexpr int ESPHOME_JPEG_QUALITY_STANDARD_MAX = 29;
constexpr int TRANSACTION_TIMEOUT_MS = 100;
constexpr int REVISION_READ_ATTEMPTS = 3;
constexpr int REVISION_RETRY_DELAY_MS = 10;

struct ResolutionMode {
  framesize_t framesize;
  uint8_t register_value;
};

constexpr ResolutionMode RESOLUTION_MODES[] = {
    {FRAMESIZE_QVGA, 0x01},  {FRAMESIZE_VGA, 0x02},     {FRAMESIZE_HD, 0x03},
    {FRAMESIZE_UXGA, 0x04},  {FRAMESIZE_FHD, 0x05},     {FRAMESIZE_5MP, 0x06},
    {FRAMESIZE_96X96, 0x07}, {FRAMESIZE_128X128, 0x08}, {FRAMESIZE_320X320, 0x09},
};

// esp32-camera supports one active sensor and its C callbacks have no user-data parameter.
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
decltype(sensor_t::set_pixformat) original_set_pixformat;
decltype(sensor_t::set_framesize) original_set_framesize;
decltype(sensor_t::set_quality) original_set_quality;
bool jpeg_prepared;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

i2c_master_dev_handle_t get_sccb_device(const sensor_t *sensor) {
  const auto *handle = get_handle_from_address(sensor->slv_addr);
  return handle == nullptr ? nullptr : *handle;
}

bool read_register(i2c_master_dev_handle_t device, uint16_t reg, uint8_t &value) {
  const uint8_t address[]{static_cast<uint8_t>(reg >> 8), static_cast<uint8_t>(reg)};
  return i2c_master_transmit_receive(device, address, sizeof(address), &value, 1, TRANSACTION_TIMEOUT_MS) == ESP_OK;
}

bool read_revision(i2c_master_dev_handle_t device, uint8_t &revision) {
  for (int attempt = 0; attempt < REVISION_READ_ATTEMPTS; ++attempt) {
    if (read_register(device, REG_REVISION, revision))
      return true;
    if (attempt + 1 < REVISION_READ_ATTEMPTS)
      vTaskDelay(pdMS_TO_TICKS(REVISION_RETRY_DELAY_MS));
  }
  return false;
}

esp_err_t write_register(i2c_master_dev_handle_t device, uint16_t reg, uint8_t value) {
  const uint8_t data[]{static_cast<uint8_t>(reg >> 8), static_cast<uint8_t>(reg), value};
  return i2c_master_transmit(device, data, sizeof(data), TRANSACTION_TIMEOUT_MS);
}

bool write_verified(i2c_master_dev_handle_t device, uint16_t reg, uint8_t value) {
  for (int attempt = 0; attempt < 20; ++attempt) {
    App.feed_wdt_if_watched();
    const esp_err_t result = write_register(device, reg, value);
    vTaskDelay(pdMS_TO_TICKS(100));
    uint8_t actual{};
    if (result == ESP_OK && read_register(device, reg, actual) && actual == value)
      return true;
  }
  ESP_LOGE(TAG, "Sensor did not apply register 0x%04X = 0x%02X", reg, value);
  return false;
}

int reset(sensor_t *sensor) {
  auto *device = get_sccb_device(sensor);
  if (device == nullptr)
    return ESP_ERR_NOT_FOUND;
  const esp_err_t result = write_register(device, REG_RESET, 0);
  if (result != ESP_OK)
    return result;
  vTaskDelay(pdMS_TO_TICKS(100));
  const esp_err_t release_result = write_register(device, REG_RESET, 1);
  vTaskDelay(pdMS_TO_TICKS(1000));
  return release_result;
}

int set_pixformat(sensor_t *sensor, pixformat_t format) {
  // esp_camera_init calls set_pixformat after set_framesize. That second write would undo the mode switch.
  if (std::exchange(jpeg_prepared, false) && format == PIXFORMAT_JPEG)
    return 0;
  return original_set_pixformat(sensor, format);
}

int set_framesize(sensor_t *sensor, framesize_t size) {
  if (sensor->pixformat != PIXFORMAT_JPEG)
    return original_set_framesize(sensor, size);

  const auto *mode = std::ranges::find(RESOLUTION_MODES, size, &ResolutionMode::framesize);
  if (mode == std::end(RESOLUTION_MODES))
    return original_set_framesize(sensor, size);

  auto *device = get_sccb_device(sensor);
  // The early PY260 needs its JPEG output running before accepting a frame size.
  if (device == nullptr || !write_verified(device, REG_PIXEL_FORMAT, JPEG_MODE))
    return -1;
  vTaskDelay(pdMS_TO_TICKS(500));

  // Keep the sensor's clock settings when changing modes on the early revision.
  if (!write_verified(device, REG_RESOLUTION, mode->register_value))
    return -1;

  sensor->status.framesize = size;
  jpeg_prepared = true;
  return 0;
}

int set_quality(sensor_t *sensor, int quality) {
  // The early PY260's highest quality can overflow the camera driver's default JPEG buffer.
  if (sensor->pixformat == PIXFORMAT_JPEG && quality > JPEG_QUALITY_LOW)
    quality = quality <= ESPHOME_JPEG_QUALITY_STANDARD_MAX ? JPEG_QUALITY_STANDARD : JPEG_QUALITY_LOW;
  return original_set_quality(sensor, quality);
}

}  // namespace

void configure_early_py260(sensor_t *sensor) {
  auto *device = get_sccb_device(sensor);
  uint8_t revision{};
  if (device == nullptr || !read_revision(device, revision)) {
    ESP_LOGW(TAG, "Could not read the PY260 revision. Using the standard camera driver");
    return;
  }
  if (revision != LEGACY_REVISION)
    return;

  ESP_LOGD(TAG, "Detected early PY260 revision (0xFF)");
  original_set_pixformat = sensor->set_pixformat;
  original_set_framesize = sensor->set_framesize;
  original_set_quality = sensor->set_quality;
  jpeg_prepared = false;
  sensor->reset = reset;
  sensor->set_pixformat = set_pixformat;
  sensor->set_framesize = set_framesize;
  sensor->set_quality = set_quality;
}

}  // namespace esphome::esp32_camera

#endif  // USE_ESP32_CAMERA_LEGACY_PY260 && CONFIG_MEGA_CCM_SUPPORT
