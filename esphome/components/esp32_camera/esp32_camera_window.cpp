#include "esp32_camera.h"

#if defined(USE_ESP32) && defined(USE_ESP32_CAMERA_WINDOW)

#include "esphome/core/log.h"

#include <algorithm>

namespace esphome::esp32_camera {

ESPHOME_LOG_TAG(TAG, "esp32_camera");

// OV2640 DSP-bank crop registers; a register number carries its bank in bit 8.
static constexpr int OV2640_REG_HSIZE = 0x0051;
static constexpr int OV2640_REG_VSIZE = 0x0052;
static constexpr int OV2640_REG_XOFFL = 0x0053;
static constexpr int OV2640_REG_YOFFL = 0x0054;
static constexpr int OV2640_REG_VHYX = 0x0055;
// A size register covers four pixels, so a crop is a multiple of four.
static constexpr int OV2640_CROP_STEP = 4;
// JPEG compresses whole 16x8 blocks; a frame that does not fill them is striped.
static constexpr int OV2640_JPEG_BLOCK_WIDTH = 16;
static constexpr int OV2640_JPEG_BLOCK_HEIGHT = 8;
// Readout the OV2640 crops out of, in the order the driver enumerates it (not exported).
static constexpr int OV2640_MODE_UXGA = 0;
static constexpr int OV2640_MODE_SVGA = 1;
static constexpr int OV2640_MODE_CIF = 2;

// 16-bit registers of the OV3660 and OV5640: x is the low byte, y the high byte, hence two apart.
static constexpr int OV_REG_START = 0x3800;   // X_ADDR_ST, Y_ADDR_ST
static constexpr int OV_REG_END = 0x3804;     // X_ADDR_END, Y_ADDR_END
static constexpr int OV_REG_TOTAL = 0x380C;   // X_TOTAL_SIZE, Y_TOTAL_SIZE
static constexpr int OV_REG_OFFSET = 0x3810;  // X_OFFSET, Y_OFFSET
static constexpr int OV_REG_PAIR_STEP = 2;
static constexpr int OV_REG_MASK = 0xFFFF;

// OV3640 crop window: 16-bit registers holding the start and size of the area read out of the array.
static constexpr int OV3640_REG_WIN_X = 0x3020;      // x start, y start
static constexpr int OV3640_REG_WIN_WIDTH = 0x3024;  // width, height
// The sensor array. A crop reaching past it is a bad readback, as in the driver's set_window().
static constexpr int OV3640_ARRAY_WIDTH = 2072;
static constexpr int OV3640_ARRAY_HEIGHT = 1548;
// OV3640 zoom sizes: a register with the high bits of both, then the low bytes of width and height. The packing
// and the output margins below follow set_window() in esp32-camera 2.2.0 sensors/ov3640.c.
static constexpr int OV3640_REG_SIZE_IN = 0x335F;
static constexpr int OV3640_REG_SIZE_OUT = 0x3362;
// The zoom output stays this much above the frame size, as the driver sets it.
static constexpr int OV3640_SCALE_MARGIN_X = 8;
static constexpr int OV3640_SCALE_MARGIN_Y = 4;

// Paged SC window registers; set_reg() selects the page. Each axis has start, end and high bits.
static constexpr int SC_REG_H_START = 0x0170;  // H start, H end, high bits of both
static constexpr int SC_REG_V_START = 0x0173;  // V start, V end, high bits of both
static constexpr int SC_REG_GROUP = 3;         // start, end and high bits of both
// The readout an SC window is placed in, and the high bits the sensor takes per edge.
struct ScWindowFormat {
  int area_width;
  int area_height;
  int edge_bits;
};
static constexpr ScWindowFormat SC101IOT_FORMAT{1280, 720, 4};
static constexpr ScWindowFormat SC030IOT_FORMAT{640, 480, 2};

using Window = ESP32Camera::Window;

/// Rounds down to a multiple of step, but no lower than step itself.
static int round_down_at_least(int value, int step) { return std::max(value - value % step, step); }

/// The six sensors that take a window; every other one is read out through registers of its own.
static bool is_window_supported(sensor_t *sensor) {
  switch (sensor->id.PID) {
    case OV2640_PID:
    case OV3640_PID:
    case OV3660_PID:
    case OV5640_PID:
    case SC101IOT_PID:
    case SC030IOT_PID:
      return true;
    default:
      return false;
  }
}

static const char *sensor_name(sensor_t *sensor) {
  const camera_sensor_info_t *info = esp_camera_sensor_get_info(&sensor->id);
  return info != nullptr ? info->name : "unknown sensor";
}

/// The OV2640's mode writes clear the colour bar bit and turn DCW on, so both are set again after them.
static void restore_mode_overrides(sensor_t *sensor) {
  if (sensor->id.PID != OV2640_PID)
    return;
  if (sensor->status.colorbar)
    sensor->set_colorbar(sensor, 1);
  if (!sensor->status.dcw)
    sensor->set_dcw(sensor, 0);
}

/// Restores the full readout the driver wants for the current frame size, so windows do not nest.
static bool restore_full_readout(sensor_t *sensor) {
  const int ret = sensor->set_framesize(sensor, sensor->status.framesize);
  restore_mode_overrides(sensor);
  if (ret != 0) {
    ESP_LOGE(TAG, "Restoring the full readout failed with %d", ret);
    return false;
  }
  return true;
}

/// A pair of x and y values as a sensor register holds them.
struct SensorPair {
  int x{0};
  int y{0};
};

/// Reads the 16-bit registers at reg and reg + 2, reporting whether they answered.
static bool read_ov_pair(sensor_t *sensor, int reg, SensorPair *value) {
  const int x = sensor->get_reg(sensor, reg, OV_REG_MASK);
  const int y = sensor->get_reg(sensor, reg + OV_REG_PAIR_STEP, OV_REG_MASK);
  if (x < 0 || y < 0) {
    ESP_LOGW(TAG, "Register 0x%04X could not be read", reg);
    return false;
  }
  value->x = x;
  value->y = y;
  return true;
}

/// Writes the 16-bit registers at reg and reg + 2, reporting whether both were written.
static bool write_ov_pair(sensor_t *sensor, int reg, int x, int y) {
  return sensor->set_reg(sensor, reg, OV_REG_MASK, x) == 0 &&
         sensor->set_reg(sensor, reg + OV_REG_PAIR_STEP, OV_REG_MASK, y) == 0;
}

/// The readout area an OV3660 or OV5640 is set to, read back from the driver's registers.
/// Reading it back keeps the frame mapping right without repeating the driver's tables.
struct OvReadout {
  SensorPair start;   // first sensor pixel that is read out
  SensorPair offset;  // margin the driver leaves to its image pipeline on each side
  SensorPair total;   // line and frame timing the driver wrote, kept as it was
  int span_x{0};      // sensor pixels that are read out
  int span_y{0};
  int factor{1};  // sensor pixels that make up one readout pixel

  int visible_x() const { return this->span_x / this->factor - 2 * this->offset.x; }
  int visible_y() const { return this->span_y / this->factor - 2 * this->offset.y; }
};

/// Reads the readout area back from the registers the driver wrote.
static bool read_ov_readout(sensor_t *sensor, OvReadout *readout) {
  SensorPair end;
  if (!read_ov_pair(sensor, OV_REG_START, &readout->start) || !read_ov_pair(sensor, OV_REG_END, &end) ||
      !read_ov_pair(sensor, OV_REG_OFFSET, &readout->offset) || !read_ov_pair(sensor, OV_REG_TOTAL, &readout->total))
    return false;

  readout->span_x = end.x - readout->start.x + 1;
  readout->span_y = end.y - readout->start.y + 1;
  // A binned sensor reads two pixels as one and hands half as many of them to its image pipeline.
  readout->factor = sensor->status.binning ? 2 : 1;
  if (readout->span_x <= 0 || readout->span_y <= 0) {
    ESP_LOGW(TAG, "The sensor reported a readout of %d by %d pixels", readout->span_x, readout->span_y);
    return false;
  }
  return true;
}

/// Keeps a window inside a frame of the given size.
static Window clamp_window(const Window &window, int frame_width, int frame_height) {
  Window rect;
  rect.width = std::min(window.width, frame_width);
  rect.height = std::min(window.height, frame_height);
  rect.offset_x = std::clamp(window.offset_x, 0, frame_width - rect.width);
  rect.offset_y = std::clamp(window.offset_y, 0, frame_height - rect.height);
  return rect;
}

/// Maps a window onto a larger area, keeping the same part of the picture and at least one pixel.
static Window scale_window(const Window &window, int frame_width, int frame_height, int area_width, int area_height) {
  Window rect;
  rect.width = std::clamp(window.width * area_width / frame_width, 1, area_width);
  rect.height = std::clamp(window.height * area_height / frame_height, 1, area_height);
  // Rounding down can ask for a pixel past the far edge.
  rect.offset_x = std::clamp(window.offset_x * area_width / frame_width, 0, area_width - rect.width);
  rect.offset_y = std::clamp(window.offset_y * area_height / frame_height, 0, area_height - rect.height);
  return rect;
}

/// Reads out a window on an OV3660 or OV5640.
static bool set_ov_window(sensor_t *sensor, const Window &window, int frame_width, int frame_height) {
  const Window frame_window = clamp_window(window, frame_width, frame_height);
  // A full-frame window is the full readout, which already has the timing and scaling the driver wants.
  if (frame_window.width == frame_width && frame_window.height == frame_height)
    return restore_full_readout(sensor);

  // Start from the full readout, or the new window would nest inside the previous one.
  if (!restore_full_readout(sensor))
    return false;
  OvReadout readout;
  if (!read_ov_readout(sensor, &readout))
    return false;

  Window crop = scale_window(frame_window, frame_width, frame_height, readout.visible_x(), readout.visible_y());
  // Mirror and flip reverse the readout, so the window is counted from the far edge of the sensor
  if (sensor->status.hmirror)
    crop.offset_x = readout.visible_x() - crop.offset_x - crop.width;
  if (sensor->status.vflip)
    crop.offset_y = readout.visible_y() - crop.offset_y - crop.height;

  // The margin is part of the readout the sensor crops away again, so a crop includes one on each side.
  const int crop_width = crop.width + 2 * readout.offset.x;
  const int crop_height = crop.height + 2 * readout.offset.y;
  const int start_x = readout.start.x + readout.factor * crop.offset_x;
  const int start_y = readout.start.y + readout.factor * crop.offset_y;
  const int end_x = start_x + readout.factor * crop_width - 1;
  const int end_y = start_y + readout.factor * crop_height - 1;

  // The sensor only scales down (OV3660 datasheet, OV5640 application note), so a crop smaller
  // than the frame cannot fill it.
  if (crop.width < frame_width || crop.height < frame_height) {
    ESP_LOGE(TAG, "A %dx%d window leaves %dx%d pixels to fill the %dx%d frame; this sensor only scales down",
             frame_window.width, frame_window.height, crop.width, crop.height, frame_width, frame_height);
    return false;
  }
  // At the same size there is nothing to scale, and the driver leaves the scaler off then too.
  const bool scale = crop.width > frame_width || crop.height > frame_height;

  const int ret =
      sensor->set_res_raw(sensor, start_x, start_y, end_x, end_y, readout.offset.x, readout.offset.y, readout.total.x,
                          readout.total.y, frame_width, frame_height, scale, sensor->status.binning);
  if (ret != 0) {
    ESP_LOGE(TAG, "Reading out %d,%d to %d,%d failed with %d", start_x, start_y, end_x, end_y, ret);
    return false;
  }

  ESP_LOGI(TAG, "Window at %d,%d of %dx%d reads out %d,%d to %d,%d and fills the %dx%d frame", frame_window.offset_x,
           frame_window.offset_y, frame_window.width, frame_window.height, start_x, start_y, end_x, end_y, frame_width,
           frame_height);
  return true;
}

/// Writes one byte to each of the registers from reg on, stopping at the first that fails.
template<size_t N> static bool write_reg_bytes(sensor_t *sensor, int reg, const int (&values)[N]) {
  for (int offset = 0; offset < static_cast<int>(N); offset++) {
    const int ret = sensor->set_reg(sensor, reg + offset, 0xFF, values[offset]);
    if (ret != 0) {
      ESP_LOGE(TAG, "Writing register 0x%04X failed with %d", reg + offset, ret);
      return false;
    }
  }
  return true;
}

/// Writes the input or output size of the OV3640 zoom.
static bool write_ov3640_size(sensor_t *sensor, int reg, int width, int height) {
  const int values[] = {((height >> 4) & 0x70) | ((width >> 8) & 0x0F), width & 0xFF, height & 0xFF};
  return write_reg_bytes(sensor, reg, values);
}

/// Reads the OV3640 crop: its start in offset_x and offset_y, its size in width and height.
static bool read_ov3640_crop(sensor_t *sensor, Window *crop) {
  SensorPair start;
  SensorPair size;
  if (!read_ov_pair(sensor, OV3640_REG_WIN_X, &start) || !read_ov_pair(sensor, OV3640_REG_WIN_WIDTH, &size))
    return false;
  if (size.x == 0 || size.y == 0 || start.x + size.x > OV3640_ARRAY_WIDTH || start.y + size.y > OV3640_ARRAY_HEIGHT) {
    ESP_LOGW(TAG, "The OV3640 reported an invalid crop: %d by %d pixels at %d,%d", size.x, size.y, start.x, start.y);
    return false;
  }
  *crop = {start.x, start.y, size.x, size.y};
  return true;
}

/// Writes the OV3640 crop.
static bool write_ov3640_crop(sensor_t *sensor, int x, int y, int width, int height) {
  if (write_ov_pair(sensor, OV3640_REG_WIN_X, x, y) && write_ov_pair(sensor, OV3640_REG_WIN_WIDTH, width, height))
    return true;
  ESP_LOGE(TAG, "Writing the crop registers of the OV3640 failed");
  return false;
}

/// Reads out a window on an OV3640. It has none of the OV3660's window registers, so the driver's
/// set_res_raw() has no effect on it: the crop and the zoom input are written instead.
static bool set_ov3640_window(sensor_t *sensor, const Window &window, int frame_width, int frame_height) {
  const Window frame_window = clamp_window(window, frame_width, frame_height);
  // A full-frame window is the full readout.
  if (frame_window.width == frame_width && frame_window.height == frame_height)
    return restore_full_readout(sensor);

  // Start from the full readout, or the new window would nest inside the previous one.
  if (!restore_full_readout(sensor))
    return false;
  Window full;
  if (!read_ov3640_crop(sensor, &full))
    return false;
  const int full_width = full.width;
  const int full_height = full.height;

  Window crop = scale_window(frame_window, frame_width, frame_height, full_width, full_height);
  // Keep the colour filter pattern in place: start and size move in steps of two pixels
  crop.offset_x -= crop.offset_x % 2;
  crop.offset_y -= crop.offset_y % 2;
  crop.width -= crop.width % 2;
  crop.height -= crop.height % 2;
  // Mirror and flip reverse the readout, so the window is counted from the far edge of the sensor
  if (sensor->status.hmirror)
    crop.offset_x = full_width - crop.offset_x - crop.width;
  if (sensor->status.vflip)
    crop.offset_y = full_height - crop.offset_y - crop.height;
  // The mirrored start can be odd when the full readout is, which would move the colour filter pattern
  crop.offset_x -= crop.offset_x % 2;
  crop.offset_y -= crop.offset_y % 2;

  // The zoom only scales down, so a crop smaller than the frame cannot fill it.
  if (crop.width <= frame_width || crop.height <= frame_height) {
    ESP_LOGE(TAG, "A %dx%d window leaves %dx%d pixels to fill the %dx%d frame; this sensor only scales down",
             frame_window.width, frame_window.height, crop.width, crop.height, frame_width, frame_height);
    return false;
  }

  // The zoom output has to stay smaller than its input
  const int scale_width = std::min(frame_width + OV3640_SCALE_MARGIN_X, crop.width - 1);
  const int scale_height = std::min(frame_height + OV3640_SCALE_MARGIN_Y, crop.height - 1);
  // The start read back after set_framesize() already carries the flip's row alignment, and an even offset keeps
  // it; setting the flip again would overwrite the low byte of the start row and move the window.
  const int start_x = full.offset_x + crop.offset_x;
  const int start_y = full.offset_y + crop.offset_y;
  if (!write_ov3640_crop(sensor, start_x, start_y, crop.width, crop.height) ||
      !write_ov3640_size(sensor, OV3640_REG_SIZE_IN, crop.width, crop.height) ||
      !write_ov3640_size(sensor, OV3640_REG_SIZE_OUT, scale_width, scale_height))
    return false;

  ESP_LOGI(TAG, "Window at %d,%d of %dx%d reads out %d,%d to %d,%d and fills the %dx%d frame", frame_window.offset_x,
           frame_window.offset_y, frame_window.width, frame_window.height, start_x, start_y, start_x + crop.width - 1,
           start_y + crop.height - 1, frame_width, frame_height);
  return true;
}

/// Reads the OV2640's full crop, in readout pixels, back; the caller restores the frame size first.
static bool read_ov2640_crop(sensor_t *sensor, Window *crop) {
  const int hsize = sensor->get_reg(sensor, OV2640_REG_HSIZE, 0xFF);
  const int vsize = sensor->get_reg(sensor, OV2640_REG_VSIZE, 0xFF);
  const int xoffl = sensor->get_reg(sensor, OV2640_REG_XOFFL, 0xFF);
  const int yoffl = sensor->get_reg(sensor, OV2640_REG_YOFFL, 0xFF);
  const int vhyx = sensor->get_reg(sensor, OV2640_REG_VHYX, 0xFF);
  if (hsize < 0 || vsize < 0 || xoffl < 0 || yoffl < 0 || vhyx < 0) {
    ESP_LOGW(TAG, "The crop registers of the OV2640 could not be read");
    return false;
  }
  // The top bit of both sizes and both offsets shares VHYX.
  crop->width = (hsize | ((vhyx & 0x08) << 5)) * OV2640_CROP_STEP;
  crop->height = (vsize | ((vhyx & 0x80) << 1)) * OV2640_CROP_STEP;
  crop->offset_x = xoffl | ((vhyx & 0x07) << 8);
  crop->offset_y = yoffl | ((vhyx & 0x70) << 4);
  if (crop->width < OV2640_CROP_STEP || crop->height < OV2640_CROP_STEP) {
    ESP_LOGW(TAG, "The OV2640 reported a crop of %d by %d pixels", crop->width, crop->height);
    return false;
  }
  return true;
}

/// The readout the frame size in use needs, as the driver's set_framesize() chooses it.
static int ov2640_mode_for(framesize_t framesize) {
  if (framesize <= FRAMESIZE_CIF)
    return OV2640_MODE_CIF;
  if (framesize <= FRAMESIZE_SVGA)
    return OV2640_MODE_SVGA;
  return OV2640_MODE_UXGA;
}

/// True when a window may change the size of the published frame; only with JPEG output.
static bool window_output_supported(sensor_t *sensor) {
  return sensor->id.PID != OV2640_PID || sensor->pixformat == PIXFORMAT_JPEG;
}

/// Reads out a window on an OV2640.
static bool set_ov2640_window(sensor_t *sensor, const Window &window, int frame_width, int frame_height) {
  Window frame_window = clamp_window(window, frame_width, frame_height);
  // Round the window itself, not just the size it is scaled to, so crop and frame stay aligned.
  if (sensor->pixformat == PIXFORMAT_JPEG) {
    frame_window.width = round_down_at_least(frame_window.width, OV2640_JPEG_BLOCK_WIDTH);
    frame_window.height = round_down_at_least(frame_window.height, OV2640_JPEG_BLOCK_HEIGHT);
    // A window smaller than one block grows to it, which can push it past the far edge.
    frame_window = clamp_window(frame_window, frame_width, frame_height);
  }
  // A full-frame window is the full readout.
  if (frame_window.width == frame_width && frame_window.height == frame_height)
    return restore_full_readout(sensor);

  // Start from the full readout, or the new window would nest inside the previous one.
  if (!restore_full_readout(sensor))
    return false;
  Window crop;
  if (!read_ov2640_crop(sensor, &crop))
    return false;

  const Window area = scale_window(frame_window, frame_width, frame_height, crop.width, crop.height);

  // The crop is a multiple of four pixels, counted from the corner of the crop in use.
  const int offset_x = std::clamp(area.offset_x - area.offset_x % OV2640_CROP_STEP, 0, crop.width - OV2640_CROP_STEP);
  const int offset_y = std::clamp(area.offset_y - area.offset_y % OV2640_CROP_STEP, 0, crop.height - OV2640_CROP_STEP);
  int width = std::min(area.width, crop.width - offset_x);
  int height = std::min(area.height, crop.height - offset_y);
  width = round_down_at_least(width, OV2640_CROP_STEP);
  height = round_down_at_least(height, OV2640_CROP_STEP);
  // Rounding the size down can leave it past the far edge when the remainder is small.
  width = std::min(width, crop.width - offset_x);
  height = std::min(height, crop.height - offset_y);

  // The crop is in readout pixels; the pipeline scales it to outputX/outputY (the window size),
  // so a crop larger than the frame cannot overrun the buffers sized for it.
  const int output_x = round_down_at_least(frame_window.width, OV2640_CROP_STEP);
  const int output_y = round_down_at_least(frame_window.height, OV2640_CROP_STEP);
  const int ret =
      sensor->set_res_raw(sensor, ov2640_mode_for(sensor->status.framesize), 0, 0, 0, crop.offset_x + offset_x,
                          crop.offset_y + offset_y, width, height, output_x, output_y, false, false);
  restore_mode_overrides(sensor);
  if (ret != 0) {
    ESP_LOGE(TAG, "Cropping to offset %d,%d size %dx%d failed with %d", crop.offset_x + offset_x,
             crop.offset_y + offset_y, width, height, ret);
    return false;
  }

  ESP_LOGI(TAG, "Window at %d,%d of %dx%d crops to offset %d,%d size %dx%d of the %dx%d readout and is scaled to %dx%d",
           frame_window.offset_x, frame_window.offset_y, frame_window.width, frame_window.height,
           crop.offset_x + offset_x, crop.offset_y + offset_y, width, height, crop.width, crop.height, output_x,
           output_y);
  return true;
}

/// Writes both edges of one axis of an SC window; the end edge is the first pixel outside it.
///
/// Not named start/end: clang-tidy reads SC_REG_H_START as a swapped argument.
static bool write_sc_axis(sensor_t *sensor, int reg, int first, int last, int edge_bits) {
  const int mask = (1 << edge_bits) - 1;
  // The high bits of both edges share the third register of the group.
  const int values[SC_REG_GROUP] = {first & 0xFF, last & 0xFF, ((first >> 8) & mask) | (((last >> 8) & mask) << 4)};
  return write_reg_bytes(sensor, reg, values);
}

/// Reads out a window on an SC101IOT or SC030IOT, counted from the corner of the sensor readout.
static bool set_sc_window(sensor_t *sensor, const Window &window, const ScWindowFormat &format) {
  const Window area = clamp_window(window, format.area_width, format.area_height);

  if (!write_sc_axis(sensor, SC_REG_H_START, area.offset_x, area.offset_x + area.width, format.edge_bits) ||
      !write_sc_axis(sensor, SC_REG_V_START, area.offset_y, area.offset_y + area.height, format.edge_bits))
    return false;

  ESP_LOGI(TAG, "Window at %d,%d of %dx%d reads out %dx%d at %d,%d of the %dx%d sensor", window.offset_x,
           window.offset_y, window.width, window.height, area.width, area.height, area.offset_x, area.offset_y,
           format.area_width, format.area_height);
  return true;
}

// The OV3640's set_framesize() fits the frame inside the crop that is set, so a window is never undone by
// it. Keep the crop from before the first window and put it back ahead of every window change. Every caller
// runs set_framesize() next, which also sets the flip's row alignment in the low byte of the start row again.
bool ESP32Camera::restore_ov3640_crop_(sensor_t *sensor) {
  if (sensor->id.PID != OV3640_PID)
    return true;
  Ov3640Crop &saved = this->ov3640_crop_;
  if (saved.width == 0) {
    Window crop;
    // Without the original crop a later window would be taken for it, so no window is applied
    if (!read_ov3640_crop(sensor, &crop))
      return false;
    saved = {static_cast<uint16_t>(crop.offset_x), static_cast<uint16_t>(crop.offset_y),
             static_cast<uint16_t>(crop.width), static_cast<uint16_t>(crop.height)};
    return true;
  }
  return write_ov3640_crop(sensor, saved.x, saved.y, saved.width, saved.height);
}

bool ESP32Camera::full_readout_(sensor_t *sensor) {
  return this->restore_ov3640_crop_(sensor) && restore_full_readout(sensor);
}

void ESP32Camera::apply_window_() {
  if (this->window_.width == 0)
    return;
  this->set_window(this->window_.offset_x, this->window_.offset_y, this->window_.width, this->window_.height);
}

void ESP32Camera::dump_window_config_(sensor_t *sensor) {
  ESP_LOGCONFIG(TAG,
                "  Sensor: %s\n"
                "  Window support: %s",
                sensor_name(sensor), YESNO(this->supports_window()));
  if (this->window_.width != 0) {
    ESP_LOGCONFIG(TAG, "  Window: offset %d,%d size %dx%d", this->window_.offset_x, this->window_.offset_y,
                  this->window_.width, this->window_.height);
  }
}

/// Reads out a window on any supported sensor, in frame pixels.
static bool apply_window(sensor_t *sensor, const Window &window, const resolution_info_t &frame) {
  switch (sensor->id.PID) {
    case OV2640_PID:
      return set_ov2640_window(sensor, window, frame.width, frame.height);
    case OV3640_PID:
      return set_ov3640_window(sensor, window, frame.width, frame.height);
    case OV3660_PID:
    case OV5640_PID:
      return set_ov_window(sensor, window, frame.width, frame.height);
    case SC101IOT_PID:
    case SC030IOT_PID: {
      // These sensors read a window out as it is, so a window of another size would be read out
      // at that size and no longer fill the frame the camera is set to.
      if (window.width != frame.width || window.height != frame.height) {
        ESP_LOGE(TAG,
                 "%s reads out a window as it is and cannot scale it, so a window has to be the size of "
                 "the %dx%d frame; %dx%d was asked for",
                 sensor_name(sensor), frame.width, frame.height, window.width, window.height);
        return false;
      }
      const ScWindowFormat &format = sensor->id.PID == SC101IOT_PID ? SC101IOT_FORMAT : SC030IOT_FORMAT;
      return set_sc_window(sensor, window, format);
    }
    default:
      // window_sensor_() already rejected every other sensor.
      return false;
  }
}

bool ESP32Camera::set_window(int offset_x, int offset_y, int width, int height) {
  sensor_t *sensor = this->window_sensor_();
  if (sensor == nullptr)
    return false;
  // Lambda values skip the schema's range checks
  if (width <= 0 || height <= 0 || offset_x < 0 || offset_y < 0) {
    ESP_LOGE(TAG, "A window at %d,%d of %dx%d is not valid", offset_x, offset_y, width, height);
    return false;
  }
  if (sensor->status.framesize >= FRAMESIZE_INVALID) {
    ESP_LOGE(TAG, "The camera is not set to a valid frame size");
    return false;
  }
  const resolution_info_t frame = resolution[sensor->status.framesize];
  if (!window_output_supported(sensor)) {
    ESP_LOGE(TAG, "%s can only read out a window with JPEG output; set pixel_format to JPEG", sensor_name(sensor));
    // A configured window that cannot be applied is not shown or retried after later setting changes
    this->window_ = {};
    return false;
  }
  const Window window{offset_x, offset_y, width, height};
  // The window would nest inside the crop that is left over, so it is only applied once the crop is back
  if (this->restore_ov3640_crop_(sensor) && apply_window(sensor, window, frame)) {
    this->window_ = window;
    return true;
  }
  // A failed crop restore or window can leave the sensor half set up; put the previous window back, or the
  // full readout
  if (this->window_.width == 0 || !this->restore_ov3640_crop_(sensor) || !apply_window(sensor, this->window_, frame)) {
    this->window_ = {};
    this->full_readout_(sensor);
  }
  return false;
}

bool ESP32Camera::reset_window() {
  sensor_t *sensor = this->window_sensor_();
  if (sensor == nullptr)
    return false;
  // An OV2640 without JPEG output takes no window, so there is none to clear. With hardware conversion its
  // set_framesize() would also switch the sensor to the converted format, which the converter cannot take.
  if (!window_output_supported(sensor)) {
    this->window_ = {};
    return true;
  }

  // set_framesize() programs the full readout again; the next captures drain stale frames on their own.
  if (!this->full_readout_(sensor))
    return false;
  this->window_ = {};

  ESP_LOGI(TAG, "Window cleared, reading out the whole sensor");
  return true;
}

bool ESP32Camera::supports_window() const {
  sensor_t *sensor = esp_camera_sensor_get();
  return sensor != nullptr && is_window_supported(sensor) && window_output_supported(sensor);
}

sensor_t *ESP32Camera::window_sensor_() const {
  if (this->driver_restart_pending_) {
    ESP_LOGE(TAG, "The camera is restarting for a new frame size; set the window afterwards");
    return nullptr;
  }
  sensor_t *sensor = esp_camera_sensor_get();
  if (sensor == nullptr) {
    ESP_LOGE(TAG, "No sensor; the camera has not finished setting up");
    return nullptr;
  }
  if (!is_window_supported(sensor)) {
    ESP_LOGE(TAG, "%s does not support windows", sensor_name(sensor));
    return nullptr;
  }
  return sensor;
}

}  // namespace esphome::esp32_camera

#endif  // USE_ESP32 && USE_ESP32_CAMERA_WINDOW
