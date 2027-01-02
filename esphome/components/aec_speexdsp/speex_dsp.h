#pragma once

#include <stdint.h>

#ifdef __cplusplus
namespace esphome::aec_speexdsp {
extern "C" {
#endif

enum { AEC_SPEEX_FRAME_SIZE = 256 };

typedef struct AecSpeexState AecSpeexState;

typedef struct {
  uint16_t filter_length;
  uint8_t noise_suppression_db;
  uint8_t echo_suppress_db;
  uint8_t echo_suppress_active_db;
  uint8_t agc_max_gain_db;
} AecSpeexConfig;

typedef struct {
  uint32_t internal;
  uint32_t external;
} AecSpeexMemory;

AecSpeexMemory aec_speex_memory(const AecSpeexState *state);
AecSpeexState *aec_speex_create(const AecSpeexConfig *config);
void aec_speex_destroy(AecSpeexState *state);

// All three buffers hold AEC_SPEEX_FRAME_SIZE samples and must be distinct.
void aec_speex_process(AecSpeexState *state, const int16_t *mic, const int16_t *reference, int16_t *output);

#ifdef __cplusplus
}
}  // namespace esphome::aec_speexdsp
#endif
