#pragma once

#ifdef __cplusplus
#include "esphome/components/aec_speexdsp/speex_dsp.h"

namespace esphome::aec_speexdsp {
extern "C" void aec_speex_test_heap(uint32_t free_bytes);
extern "C" void aec_speex_test_round_trip(AecSpeexState *state, float *data);
}  // namespace esphome::aec_speexdsp
#else
#include <stdlib.h>
#include <math.h>

// Simulate the internal heap budget for one state and filter allocation per test.
enum { MALLOC_CAP_INTERNAL = 1, MALLOC_CAP_8BIT = 2, MALLOC_CAP_SPIRAM = 4 };
static uint32_t internal_free;
static void *internal_buffers[2];
static size_t internal_count;

void aec_speex_test_heap(uint32_t free_bytes) {
  internal_free = free_bytes;
  internal_count = 0;
}

static size_t heap_caps_get_free_size(uint32_t caps) { return internal_free; }

static void *heap_caps_aligned_calloc(size_t alignment, size_t count, size_t size, uint32_t caps) {
  void *p = calloc(count, size);
  if (caps & MALLOC_CAP_INTERNAL) {
    internal_free -= count * size;
    internal_buffers[internal_count++] = p;
  }
  return p;
}

static int esp_ptr_internal(const void *p) {
  for (size_t i = 0; i < internal_count; i++) {
    if (internal_buffers[i] == p)
      return 1;
  }
  return 0;
}

#define heap_caps_free free

typedef int esp_err_t;
enum { ESP_OK = 0, ESP_ERR_DSP_REINITIALIZED = 1, dsps_fft4r_w_table_size = 2048 };
#define dsps_fft4r_init_fc32(table, n) ESP_OK
#define dsps_bit_rev4r_fc32(data, n) ((void) 0)

// ESP-DSP is only built for ESP32. Supply the same unscaled complex FFT in natural order,
// leaving the real packing, scaling, inverse transform and adaptive filters under test.
static void dsps_fft4r_fc32(float *data, int n) {
  for (int i = 1, j = 0; i < n; ++i) {
    int bit = n / 2;
    while (j & bit) {
      j ^= bit;
      bit >>= 1;
    }
    j ^= bit;
    if (i < j) {
      for (int k = 0; k < 2; k++) {
        float tmp = data[2 * i + k];
        data[2 * i + k] = data[2 * j + k];
        data[2 * j + k] = tmp;
      }
    }
  }
  for (int width = 2; width <= n; width *= 2) {
    for (int k = 0; k < width / 2; k++) {
      float angle = -2.f * (float) M_PI * k / width;
      float c = cosf(angle), s = sinf(angle);
      for (int i = 2 * k; i < 2 * n; i += 2 * width) {
        int j = i + width;
        float real = c * data[j] - s * data[j + 1];
        float imag = s * data[j] + c * data[j + 1];
        data[j] = data[i] - real;
        data[j + 1] = data[i + 1] - imag;
        data[i] += real;
        data[i + 1] += imag;
      }
    }
  }
}
#endif
