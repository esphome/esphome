// Floating-point SpeexDSP subset adapted from matt123p/esphome-aec (9aadd1b).
// Mono MDF echo cancellation and residual suppression at 16 kHz.
// See README.md for the license on the ESP32 adaptations.

/* Copyright (C) 2003-2008 Jean-Marc Valin
   Copyright (C) 2003 Epic Games (written by Jean-Marc Valin)
   Copyright (C) 2004-2006 Epic Games
   Redistribution and use in source and binary forms, with or without
   modification, are permitted provided that the following conditions are
   met:

   1. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.

   2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.

   3. The name of the author may not be used to endorse or promote products
   derived from this software without specific prior written permission.

   THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
   IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
   OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
   DISCLAIMED. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT,
   INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
   (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
   SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
   HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
   STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN
   ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
   POSSIBILITY OF SUCH DAMAGE.
*/

/* Copyright (C) 2002-2008 Jean-Marc Valin
   Copyright 2002-2008 Xiph.org Foundation
   Redistribution and use in source and binary forms, with or without
   modification, are permitted provided that the following conditions
   are met:

   - Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.

   - Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.

   - Neither the name of the Xiph.org Foundation nor the names of its
   contributors may be used to endorse or promote products derived from
   this software without specific prior written permission.

   THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
   ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
   LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
   A PARTICULAR PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR
   CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
   EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
   PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
   PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
   LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
   NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
   SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

*/

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S3) || defined(USE_HOST)
#include "speex_dsp.h"
#include <math.h>
#include <string.h>
#ifdef USE_HOST
#include "aec_speexdsp/dsp_test_backend.h"
#define ESP_LOGW(...) ((void) 0)
#else
#include "esp_dsp.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#endif

enum {
  FRAME = AEC_SPEEX_FRAME_SIZE,
  RATE = 16000,
  FFT_SIZE = 2 * FRAME,
  NB_BANDS = 24,
  BINS = FRAME + NB_BANDS,
  MAX_PARTITIONS = 16
};

// The S3 vector FFT needs 16-byte alignment. Both stages use the same workspace, sequentially.
typedef struct {
  _Alignas(16) float mem[FFT_SIZE];
  float twiddles[FFT_SIZE];
} FFT;

static void fft_init(FFT *table) {
  const int ncfft = FRAME;
  const float pi = 3.14159265358979323846f;
  for (int k = 0; k < ncfft; k++) {
    const float phase = pi * (((float) k) / ncfft + 0.5f);
    table->twiddles[2 * k] = cosf(phase);
    table->twiddles[2 * k + 1] = sinf(phase);
  }
}

// Pack pairs of real samples as a complex radix-4 transform.
static void spx_fft(FFT *t, const float *in, float *out) {
  const int N = FFT_SIZE;
  const int ncfft = N / 2;
  float *mem = t->mem;
  const float scale = 1.f / N;
  for (int i = 0; i < N; i++)
    mem[i] = in[i];

  dsps_fft4r_fc32(mem, ncfft);
  dsps_bit_rev4r_fc32(mem, ncfft);

  /* Convert the N/2 complex FFT into an N-point real spectrum while writing
   * Speex's packed layout directly.  This replaces ESP-DSP's scalar
   * dsps_cplx2real_fc32 pass on P4 and folds in the required 1/N scaling. */
  out[0] = (mem[0] + mem[1]) * scale;
  out[N - 1] = (mem[0] - mem[1]) * scale;
  for (int k = 1; k <= ncfft / 2; k++) {
    const int nk = ncfft - k;
    const float f1_re = mem[2 * k] + mem[2 * nk];
    const float f1_im = mem[2 * k + 1] - mem[2 * nk + 1];
    const float f2_re = mem[2 * k] - mem[2 * nk];
    const float f2_im = mem[2 * k + 1] + mem[2 * nk + 1];
    const float c = t->twiddles[2 * k];
    const float s = t->twiddles[2 * k + 1];
    /* Forward super-twiddle is conjugate(twiddles[k]). */
    const float tw_re = f2_re * c + f2_im * s;
    const float tw_im = f2_im * c - f2_re * s;

    out[2 * k - 1] = 0.5f * (f1_re + tw_re) * scale;
    out[2 * k] = 0.5f * (f1_im + tw_im) * scale;
    out[2 * nk - 1] = 0.5f * (f1_re - tw_re) * scale;
    out[2 * nk] = 0.5f * (tw_im - f1_im) * scale;
  }
}

static void spx_ifft(FFT *t, const float *in, float *out) {
  const int N = FFT_SIZE;
  const int ncfft = N / 2;
  float *mem = t->mem;
  const float *tw = t->twiddles;

  /* Undo the real-FFT post-processing.  These factors intentionally match
   * kiss_fftri2: its unscaled inverse is the contract expected by Speex. */
  mem[0] = in[0] + in[N - 1];
  /* Conjugate bin zero too: its imaginary part encodes DC minus Nyquist.
     Missing this sign corrupts every odd time sample by a constant. */
  mem[1] = in[N - 1] - in[0];
  for (int k = 1; k <= ncfft / 2; k++) {
    const int nk = ncfft - k;
    const float fk_re = in[2 * k - 1];
    const float fk_im = in[2 * k];
    const float fnkc_re = in[2 * nk - 1];
    const float fnkc_im = -in[2 * nk];
    const float fek_re = fk_re + fnkc_re;
    const float fek_im = fk_im + fnkc_im;
    const float tmp_re = fk_re - fnkc_re;
    const float tmp_im = fk_im - fnkc_im;
    const float fok_re = tmp_re * tw[2 * k] - tmp_im * tw[2 * k + 1];
    const float fok_im = tmp_im * tw[2 * k] + tmp_re * tw[2 * k + 1];

    mem[2 * k] = fek_re + fok_re;
    mem[2 * k + 1] = -(fek_im + fok_im); /* conjugate for inverse FFT */
    mem[2 * nk] = fek_re - fok_re;
    mem[2 * nk + 1] = fek_im - fok_im; /* conjugate of conjugated result */
  }

  /* Unscaled inverse complex FFT: conj(FFT(conj(x))).  There must be no
   * additional 1/N here because spx_fft already scaled its output by 1/N. */
  dsps_fft4r_fc32(mem, ncfft);
  dsps_bit_rev4r_fc32(mem, ncfft);
  for (int i = 0; i < ncfft; i++) {
    out[2 * i] = mem[2 * i];
    out[2 * i + 1] = -mem[2 * i + 1];
  }
}

#define MAX_VALUE(a, b) ((a) > (b) ? (a) : (b))
#define MIN_VALUE(a, b) ((a) < (b) ? (a) : (b))
static inline int16_t spx_word2int(float x) {
  if (x < -32767.5f)
    return -32768;
  if (x > 32766.5f)
    return 32767;
  return (int16_t) (x + ((x >= 0.f) ? (.5f) : (-.5f)));
  ;
}

typedef struct {
  uint8_t bank_left[FRAME], bank_right[FRAME];
  float filter_left[FRAME], filter_right[FRAME];
} FilterBank;

static void filterbank_init(FilterBank *bank) {
  const int banks = NB_BANDS, len = FRAME;
  const float sampling = RATE;
  float df;
  float max_mel, mel_interval;
  int i;
  int id1;
  int id2;
  df = sampling / (2.f * len);
  max_mel = 13.1f * atanf(.00074f * (sampling / 2)) + 2.24f * atanf(sampling / 2 * (sampling / 2) * 1.85e-8f) +
            1e-4f * (sampling / 2);
  mel_interval = max_mel / (banks - 1);
  for (i = 0; i < len; i++) {
    float curr_freq;
    float mel;
    float val;
    curr_freq = i * df;
    mel = 13.1f * atanf(.00074f * curr_freq) + 2.24f * atanf(curr_freq * curr_freq * 1.85e-8f) + 1e-4f * curr_freq;
    if (mel > max_mel)
      break;
    id1 = (int) (mel / mel_interval);
    if (id1 > banks - 2) {
      id1 = banks - 2;
      val = 1.f;
    } else {
      val = (mel - id1 * mel_interval) / mel_interval;
    }
    id2 = id1 + 1;
    bank->bank_left[i] = id1;
    bank->filter_left[i] = 1.f - val;
    bank->bank_right[i] = id2;
    bank->filter_right[i] = val;
  }
}

static void filterbank_compute_bank32(FilterBank *bank, float *ps, float *mel) {
  int i;
  memset(mel, 0, NB_BANDS * sizeof(*mel));
  /* The 24-band bank has two adjacent scatter destinations per FFT bin.
     Four-bin unrolling reduces index/branch overhead and exposes the two
     independent accumulations to the floating-point pipeline. */
  for (i = 0; i < FRAME - 3; i += 4) {
    do {
      const int p = i + 0;
      mel[bank->bank_left[p]] += bank->filter_left[p] * ps[p];
      mel[bank->bank_right[p]] += bank->filter_right[p] * ps[p];
    } while (0);
    do {
      const int p = i + 1;
      mel[bank->bank_left[p]] += bank->filter_left[p] * ps[p];
      mel[bank->bank_right[p]] += bank->filter_right[p] * ps[p];
    } while (0);
    do {
      const int p = i + 2;
      mel[bank->bank_left[p]] += bank->filter_left[p] * ps[p];
      mel[bank->bank_right[p]] += bank->filter_right[p] * ps[p];
    } while (0);
    do {
      const int p = i + 3;
      mel[bank->bank_left[p]] += bank->filter_left[p] * ps[p];
      mel[bank->bank_right[p]] += bank->filter_right[p] * ps[p];
    } while (0);
  }
  for (; i < FRAME; i++) {
    mel[bank->bank_left[i]] += bank->filter_left[i] * ps[i];
    mel[bank->bank_right[i]] += bank->filter_right[i] * ps[i];
  }
}

static void filterbank_compute_psd16(FilterBank *bank, float *mel, float *ps) {
  int i;
  for (i = 0; i < FRAME - 3; i += 4) {
    do {
      const int p = i + 0;
      ps[p] = mel[bank->bank_left[p]] * bank->filter_left[p] + mel[bank->bank_right[p]] * bank->filter_right[p];
    } while (0);
    do {
      const int p = i + 1;
      ps[p] = mel[bank->bank_left[p]] * bank->filter_left[p] + mel[bank->bank_right[p]] * bank->filter_right[p];
    } while (0);
    do {
      const int p = i + 2;
      ps[p] = mel[bank->bank_left[p]] * bank->filter_left[p] + mel[bank->bank_right[p]] * bank->filter_right[p];
    } while (0);
    do {
      const int p = i + 3;
      ps[p] = mel[bank->bank_left[p]] * bank->filter_left[p] + mel[bank->bank_right[p]] * bank->filter_right[p];
    } while (0);
  }
}

static const float MIN_LEAK = .005f;
/* Constants for the two-path filter */
static const float VAR1_SMOOTH = .36f;
static const float VAR2_SMOOTH = .7225f;
static const float VAR1_UPDATE = .5f;
static const float VAR2_UPDATE = .25f;
static const float VAR_BACKTRACK = 4.f;
/** Speex echo cancellation state. */
typedef struct {
  int M;
  int partition_index;
  int adapted;
  int saturated;
  int divergence_count;
  float spec_average;
  float beta0;
  float beta_max;
  float sum_adapt;
  float leak_estimate;
  float e[FFT_SIZE];  /* scratch */
  float x[FFT_SIZE];  /* Far-end input buffer (2N) */
  float *X;           /* Far-end buffer (M+1 frames) in frequency domain */
  int X_head;         /* Physical partition containing the newest spectrum */
  float input[FRAME]; /* scratch */
  float y[FFT_SIZE];  /* scratch */
  float last_y[FFT_SIZE];
  float Y[FFT_SIZE]; /* scratch */
  float E[FFT_SIZE];
  float *W;                 /* (Background) filter weights */
  float *foreground;        /* Foreground filter weights */
  float Davg1;              /* 1st recursive average of the residual power difference */
  float Davg2;              /* 2nd recursive average of the residual power difference */
  float Dvar1;              /* Estimated variance of 1st estimator */
  float Dvar2;              /* Estimated variance of 2nd estimator */
  float power[FRAME + 1];   /* Power of the far-end signal */
  float power_1[FRAME + 1]; /* Inverse power of far-end */
  float wtmp[FFT_SIZE];     /* scratch */
  float Rf[FRAME + 1];      /* scratch */
  float Yf[FRAME + 1];      /* scratch */
  float Xf[FRAME + 1];      /* scratch */
  float Eh[FRAME + 1];
  float Yh[FRAME + 1];
  float Pey;
  float Pyy;
  float window[FFT_SIZE];
  float prop[MAX_PARTITIONS];
  FFT *fft_table;
  float memX, memD, memE;
  float preemph;
  float notch_radius;
  float notch_mem[2];
} SpeexEchoState;

static inline void filter_dc_notch16(const int16_t *in, float radius, float *out, int len, float *mem, int stride) {
  int i;
  float den2;
  den2 = radius * radius + .7f * (1 - radius) * (1 - radius);
  for (i = 0; i < len; i++) {
    float vin = in[i * stride];
    float vout = mem[0] + vin;
    mem[0] = mem[1] + 2 * (-vin + radius * vout);
    mem[1] = vin - den2 * vout;
    out[i] = radius * vout;
  }
}

static inline __attribute__((always_inline, hot)) float mdf_inner_prod(const float *x, const float *y, int len) {
  float sum0 = 0, sum1 = 0, sum2 = 0, sum3 = 0;
  while (len >= 8) {
    sum0 += x[0] * y[0] + x[4] * y[4];
    sum1 += x[1] * y[1] + x[5] * y[5];
    sum2 += x[2] * y[2] + x[6] * y[6];
    sum3 += x[3] * y[3] + x[7] * y[7];
    x += 8;
    y += 8;
    len -= 8;
  }
  while (len--)
    sum0 += *x++ * *y++;
  return sum0 + sum1 + sum2 + sum3;
}

/** Compute power spectrum of a half-complex (packed) vector */
static inline void power_spectrum(const float *X, float *ps, int N) {
  int i, j;
  ps[0] = X[0] * X[0];
  for (i = 1, j = 1; i < N - 1; i += 2, j++) {
    ps[j] = X[i] * X[i] + X[i + 1] * X[i + 1];
  }
  ps[j] = X[i] * X[i];
}

/** Compute cross-power spectrum of a half-complex (packed) vectors and add to acc */
static inline __attribute__((always_inline, hot)) void spectral_mul_accum(const float *__restrict__ X,
                                                                          const float *__restrict__ Y,
                                                                          float *__restrict__ acc, int N, int M,
                                                                          int clear) {
  int i, j;
  if (clear)
    memset(acc, 0, N * sizeof(*acc));
  for (j = 0; j < M; j++) {
    acc[0] += X[0] * Y[0];
    /* Two independent packed complex bins per iteration expose enough
       instruction-level parallelism for both the P4 and S3 FP pipelines. */
    for (i = 1; i < N - 4; i += 4) {
      acc[i] += X[i] * Y[i] - X[i + 1] * Y[i + 1];
      acc[i + 1] += X[i + 1] * Y[i] + X[i] * Y[i + 1];
      acc[i + 2] += X[i + 2] * Y[i + 2] - X[i + 3] * Y[i + 3];
      acc[i + 3] += X[i + 3] * Y[i + 2] + X[i + 2] * Y[i + 3];
    }
    for (; i < N - 1; i += 2) {
      acc[i] += X[i] * Y[i] - X[i + 1] * Y[i + 1];
      acc[i + 1] += X[i + 1] * Y[i] + X[i] * Y[i + 1];
    }
    acc[i] += X[i] * Y[i];
    X += N;
    Y += N;
  }
}

/* Traverse the circular history in two contiguous spans. Accumulation order
   remains newest-to-oldest, exactly as in the former shifted array. */
static inline __attribute__((always_inline, hot)) void spectral_mul_accum_history(const SpeexEchoState *st,
                                                                                  const float *weights, float *acc) {
  const int N = FFT_SIZE;
  const int first = MIN_VALUE(st->M, st->M + 1 - st->X_head);
  spectral_mul_accum(st->X + st->X_head * N, weights, acc, N, first, 1);
  if (first < st->M)
    spectral_mul_accum(st->X, weights + first * N, acc, N, st->M - first, 0);
}

/* The original MDF writes a complete PHI vector and immediately reads it
   back to add it to W.  Updating W directly removes two N-float memory
   streams from the hottest adaptation loop. */
static inline __attribute__((always_inline, hot)) void weighted_spectral_update(const float *__restrict__ w,
                                                                                const float p,
                                                                                const float *__restrict__ X,
                                                                                const float *__restrict__ Y,
                                                                                float *__restrict__ weights, int N) {
  int i, j;
  float scale = p * w[0];
  weights[0] += scale * X[0] * Y[0];
  for (i = 1, j = 1; i < N - 4; i += 4, j += 2) {
    const float scale0 = p * w[j];
    const float scale1 = p * w[j + 1];
    weights[i] += scale0 * (X[i] * Y[i] + X[i + 1] * Y[i + 1]);
    weights[i + 1] += scale0 * (-X[i + 1] * Y[i] + X[i] * Y[i + 1]);
    weights[i + 2] += scale1 * (X[i + 2] * Y[i + 2] + X[i + 3] * Y[i + 3]);
    weights[i + 3] += scale1 * (-X[i + 3] * Y[i + 2] + X[i + 2] * Y[i + 3]);
  }
  for (; i < N - 1; i += 2, j++) {
    scale = p * w[j];
    weights[i] += scale * (X[i] * Y[i] + X[i + 1] * Y[i + 1]);
    weights[i + 1] += scale * (-X[i + 1] * Y[i] + X[i] * Y[i + 1]);
  }
  weights[i] += p * w[j] * X[i] * Y[i];
}

static inline void mdf_adjust_prop(const float *W, int N, int M, float *prop) {
  int i, j;
  float max_sum = 1;
  float prop_sum = 1;
  for (i = 0; i < M; i++) {
    float tmp = 1;

    for (j = 0; j < N; j++)
      tmp += W[i * N + j] * W[i * N + j];
    prop[i] = sqrtf(tmp);
    if (prop[i] > max_sum)
      max_sum = prop[i];
  }
  for (i = 0; i < M; i++) {
    prop[i] += .1f * max_sum;
    prop_sum += prop[i];
  }
  for (i = 0; i < M; i++) {
    prop[i] = .99f * prop[i] / prop_sum;
  }
}

static void echo_init(SpeexEchoState *st) {
  int i;
  const int N = FFT_SIZE, M = st->M;
  st->spec_average = ((float) FRAME) / ((float) RATE);
  st->beta0 = 2.0f * FRAME / RATE;
  st->beta_max = .5f * FRAME / RATE;
  for (i = 0; i < N; i++)
    st->window[i] = .5f - .5f * cosf(2.f * (float) M_PI * i / N);
  for (i = 0; i <= FRAME; i++)
    st->power_1[i] = 1.f;
  {
    float sum = 0;
    /* Ratio of ~10 between adaptation rate of first and last block */
    float decay = expf(-(2.4f / ((float) M)));
    st->prop[0] = .7f;
    sum = st->prop[0];
    for (i = 1; i < M; i++) {
      st->prop[i] = st->prop[i - 1] * decay;
      sum = sum + st->prop[i];
    }
    for (i = M - 1; i >= 0; i--) {
      st->prop[i] = .8f * st->prop[i] / sum;
    }
  }
  st->preemph = .9f;
  st->notch_radius = .982f;
  st->Pey = st->Pyy = 1.f;
}

static void speex_echo_state_reset(SpeexEchoState *st) {
  int i, M, N;
  st->partition_index = 0;
  st->divergence_count = 0;
  N = FFT_SIZE;
  M = st->M;

  for (i = 0; i < N * M; i++)
    st->W[i] = 0;
  for (i = 0; i < N * M; i++)
    st->foreground[i] = 0;
  for (i = 0; i < N * (M + 1); i++)
    st->X[i] = 0;
  st->X_head = 0;
  for (i = 0; i <= FRAME; i++) {
    st->power[i] = 0;
    st->power_1[i] = 1.f;
    st->Eh[i] = 0;
    st->Yh[i] = 0;
  }
  for (i = 0; i < N; i++) {
    st->last_y[i] = 0;
  }
  for (i = 0; i < N; i++) {
    st->E[i] = 0;
  }
  for (i = 0; i < N; i++) {
    st->x[i] = 0;
  }
  for (i = 0; i < 2; i++)
    st->notch_mem[i] = 0;
  st->memD = st->memE = 0;
  st->memX = 0;
  st->saturated = 0;
  st->adapted = 0;
  st->sum_adapt = 0;
  st->Pey = st->Pyy = 1.f;
  st->Davg1 = st->Davg2 = 0;
  st->Dvar1 = st->Dvar2 = 0.f;
}

static void speex_echo_cancellation(SpeexEchoState *st, const int16_t *in, const int16_t *far_end, int16_t *out) {
  int i, j;
  int N, M;
  float Syy, See, Sxx, Sdd, Sff;
  float Dbf;
  int update_foreground;
  float Sey;
  float ss, ss_1;
  float Pey = 1.f, Pyy = 1.f;
  float alpha, alpha_1;
  float RER;
  float tmp32;
  N = FFT_SIZE;
  M = st->M;

  if (++st->partition_index >= M - 1)
    st->partition_index = 0;
  ss = .35f / M;
  ss_1 = 1 - ss;
  /* Apply a notch filter to make sure DC doesn't end up causing problems */
  filter_dc_notch16(in, st->notch_radius, st->input, FRAME, st->notch_mem, 1);
  /* Copy input data to buffer and apply pre-emphasis */
  /* Copy input data to buffer */
  for (i = 0; i < FRAME; i++) {
    float tmp32;

    tmp32 = st->input[i] - st->preemph * st->memD;
    st->memD = st->input[i];
    st->input[i] = tmp32;
  }

  for (i = 0; i < FRAME; i++) {
    float tmp32;
    st->x[i] = st->x[i + FRAME];
    tmp32 = far_end[i] - st->preemph * st->memX;
    st->x[i + FRAME] = tmp32;
    st->memX = far_end[i];
  }

  st->X_head = st->X_head == 0 ? M : st->X_head - 1;
  spx_fft(st->fft_table, st->x, &st->X[st->X_head * N]);

  Sxx = mdf_inner_prod(st->x + FRAME, st->x + FRAME, FRAME);

  /* Compute foreground filter */
  spectral_mul_accum_history(st, st->foreground, st->Y);
  spx_ifft(st->fft_table, st->Y, st->e);
  for (i = 0; i < FRAME; i++)
    st->e[i] = st->input[i] - st->e[i + FRAME];
  Sff = mdf_inner_prod(st->e, st->e, FRAME);

  /* Adjust proportional adaptation rate */
  if (st->adapted)
    mdf_adjust_prop(st->W, N, M, st->prop);
  /* Compute weight gradient */
  if (st->saturated == 0) {
    for (j = M - 1; j >= 0; j--) {
      int partition = st->X_head + j + 1;
      if (partition >= M + 1)
        partition -= M + 1;
      weighted_spectral_update(st->power_1, st->prop[j], &st->X[partition * N], st->E, &st->W[j * N], N);
    }
  } else {
    st->saturated--;
  }

  /* Update weight to prevent circular convolution (MDF / AUMDF) */
  for (j = 0; j < M; j++) {
    /* This is a variant of the Alternatively Updated MDF (AUMDF) */
    if (j == 0 || st->partition_index == j - 1) {
      spx_ifft(st->fft_table, &st->W[j * N], st->wtmp);
      for (i = FRAME; i < N; i++) {
        st->wtmp[i] = 0;
      }
      spx_fft(st->fft_table, st->wtmp, &st->W[j * N]);
    }
  }

  /* Difference in response, this is used to estimate the variance of our residual power estimate */
  spectral_mul_accum_history(st, st->W, st->Y);
  spx_ifft(st->fft_table, st->Y, st->y);
  for (i = 0; i < FRAME; i++)
    st->e[i] = st->e[i + FRAME] - st->y[i + FRAME];
  Dbf = 10 + mdf_inner_prod(st->e, st->e, FRAME);
  for (i = 0; i < FRAME; i++)
    st->e[i] = st->input[i] - st->y[i + FRAME];
  See = mdf_inner_prod(st->e, st->e, FRAME);

  /* Logic for updating the foreground filter */
  /* For two time windows, compute the mean of the energy difference, as well as the variance */
  st->Davg1 = .6f * st->Davg1 + .4f * (Sff - See);
  st->Davg2 = .85f * st->Davg2 + .15f * (Sff - See);
  st->Dvar1 = VAR1_SMOOTH * st->Dvar1 + .4f * Sff * (.4f * Dbf);
  st->Dvar2 = VAR2_SMOOTH * st->Dvar2 + .15f * Sff * (.15f * Dbf);

  update_foreground = 0;
  /* Check if we have a statistically significant reduction in the residual echo */
  /* Note that this is *not* Gaussian, so we need to be careful about the longer tail */
  if ((Sff - See) * fabsf(Sff - See) > Sff * Dbf)
    update_foreground = 1;
  else if (st->Davg1 * fabsf(st->Davg1) > VAR1_UPDATE * st->Dvar1)
    update_foreground = 1;
  else if (st->Davg2 * fabsf(st->Davg2) > VAR2_UPDATE * st->Dvar2)
    update_foreground = 1;

  if (update_foreground) {
    st->Davg1 = st->Davg2 = 0;
    st->Dvar1 = st->Dvar2 = 0.f;
    /* Copy background filter to foreground filter */
    memcpy(st->foreground, st->W, N * M * sizeof(*st->foreground));
    /* Apply a smooth transition so as to not introduce blocking artifacts */
    for (i = 0; i < FRAME; i++)
      st->e[i + FRAME] = st->window[i + FRAME] * st->e[i + FRAME] + st->window[i] * st->y[i + FRAME];
  } else {
    int reset_background = 0;
    /* Otherwise, check if the background filter is significantly worse */
    if (-(Sff - See) * fabsf(Sff - See) > VAR_BACKTRACK * (Sff * Dbf))
      reset_background = 1;
    if (-st->Davg1 * fabsf(st->Davg1) > VAR_BACKTRACK * st->Dvar1)
      reset_background = 1;
    if (-st->Davg2 * fabsf(st->Davg2) > VAR_BACKTRACK * st->Dvar2)
      reset_background = 1;
    if (reset_background) {
      /* Copy foreground filter to background filter */
      memcpy(st->W, st->foreground, N * M * sizeof(*st->W));

      for (i = 0; i < FRAME; i++)
        st->y[i + FRAME] = st->e[i + FRAME];
      for (i = 0; i < FRAME; i++)
        st->e[i] = st->input[i] - st->y[i + FRAME];

      See = Sff;
      st->Davg1 = st->Davg2 = 0;
      st->Dvar1 = st->Dvar2 = 0.f;
    }
  }
  Sey = Syy = Sdd = 0;
  /* Compute error signal (for the output with de-emphasis) */
  for (i = 0; i < FRAME; i++) {
    float tmp_out;
    tmp_out = st->input[i] - st->e[i + FRAME];
    tmp_out = tmp_out + st->preemph * st->memE;
    /* This is an arbitrary test for saturation in the microphone signal */
    if (in[i] <= -32000 || in[i] >= 32000) {
      if (st->saturated == 0)
        st->saturated = 1;
    }
    out[i] = spx_word2int(tmp_out);
    st->memE = tmp_out;
  }
  /* Compute error signal (filter update version) */
  for (i = 0; i < FRAME; i++) {
    st->e[i + FRAME] = st->e[i];
    st->e[i] = 0;
  }
  /* Compute a bunch of correlations */
  Sey += mdf_inner_prod(st->e + FRAME, st->y + FRAME, FRAME);
  Syy += mdf_inner_prod(st->y + FRAME, st->y + FRAME, FRAME);
  Sdd += mdf_inner_prod(st->input, st->input, FRAME);
  /* Convert error to frequency domain */
  spx_fft(st->fft_table, st->e, st->E);
  for (i = 0; i < FRAME; i++)
    st->y[i] = 0;
  spx_fft(st->fft_table, st->y, st->Y);
  /* Compute power spectrum of echo (X), error (E) and filter response (Y) */
  power_spectrum(st->E, st->Rf, N);
  power_spectrum(st->Y, st->Yf, N);

  /* Reset on invalid energy or sustained filter divergence. */
  if (!(Syy >= 0 && Sxx >= 0 && See >= 0) || !(Sff < N * 1e9f && Syy < N * 1e9f && Sxx < N * 1e9f)) {
    st->divergence_count += 50;
    for (i = 0; i < FRAME; i++)
      out[i] = 0;
  } else if (Sff > Sdd + N * 10000.f) {
    st->divergence_count++;
  } else {
    st->divergence_count = 0;
  }
  if (st->divergence_count >= 50) {
    ESP_LOGW("aec_speexdsp", "Echo filter reset");
    speex_echo_state_reset(st);
    return;
  }
  /* Add a small noise floor to make sure not to have problems when dividing */
  See = MAX_VALUE(See, N * 100.f);
  // Keep the far-end energy scaling used in the Speex adaptation rule.
  Sxx *= 2;
  power_spectrum(st->X + st->X_head * N, st->Xf, N);

  /* Smooth far end energy estimate over time */
  for (j = 0; j <= FRAME; j++)
    st->power[j] = ss_1 * st->power[j] + 1 + ss * st->Xf[j];
  /* Compute filtered spectra and (cross-)correlations */
  for (j = FRAME; j >= 0; j--) {
    float Eh, Yh;
    Eh = st->Rf[j] - st->Eh[j];
    Yh = st->Yf[j] - st->Yh[j];
    Pey = Pey + Eh * Yh;
    Pyy = Pyy + Yh * Yh;
    st->Eh[j] = (1 - st->spec_average) * st->Eh[j] + st->spec_average * st->Rf[j];
    st->Yh[j] = (1 - st->spec_average) * st->Yh[j] + st->spec_average * st->Yf[j];
  }
  Pyy = sqrtf(Pyy);
  Pey = Pey / Pyy;
  /* Compute correlation update rate */
  tmp32 = st->beta0 * Syy;
  if (tmp32 > st->beta_max * See)
    tmp32 = st->beta_max * See;
  alpha = tmp32 / See;
  alpha_1 = 1.f - alpha;
  /* Update correlations (recursive average) */
  st->Pey = alpha_1 * st->Pey + alpha * Pey;
  st->Pyy = alpha_1 * st->Pyy + alpha * Pyy;
  if (st->Pyy < 1.f)
    st->Pyy = 1.f;
  /* Bound the leakage estimate. */
  if (st->Pey < MIN_LEAK * st->Pyy)
    st->Pey = MIN_LEAK * st->Pyy;
  if (st->Pey > st->Pyy)
    st->Pey = st->Pyy;
  /* leak_estimate is the linear regression result */
  st->leak_estimate = st->Pey / st->Pyy;
  /* Compute Residual to Error Ratio */
  RER = (.0001f * Sxx + 3.f * (st->leak_estimate * Syy)) / See;
  /* Check for y in e (lower bound on RER) */
  if (RER < Sey * Sey / (1 + See * Syy))
    RER = Sey * Sey / (1 + See * Syy);
  if (RER > .5f)
    RER = .5f;
  /* We consider that the filter has had minimal adaptation if the following is true*/
  if (!st->adapted && st->sum_adapt > M && st->leak_estimate * Syy > .03f * Syy) {
    st->adapted = 1;
  }
  if (st->adapted) {
    /* Normal learning rate calculation once we're past the minimal adaptation phase */
    for (i = 0; i <= FRAME; i++) {
      float r, e;
      /* Compute frequency-domain adaptation mask */
      r = st->leak_estimate * st->Yf[i];
      e = st->Rf[i] + 1;
      if (r > .5f * e)
        r = .5f * e;
      r = .7f * r + .3f * (RER * e);

      st->power_1[i] = r / (e * (st->power[i] + 10));
    }
  } else {
    /* Temporary adaptation rate if filter is not yet adapted enough */
    float adapt_rate = 0;
    if (Sxx > N * 1000.f) {
      tmp32 = .25f * Sxx;
      if (tmp32 > .25f * See)
        tmp32 = .25f * See;
      adapt_rate = tmp32 / See;
    }
    for (i = 0; i <= FRAME; i++)
      st->power_1[i] = adapt_rate / (st->power[i] + 10);

    st->sum_adapt = st->sum_adapt + adapt_rate;
  }

  for (i = 0; i < FRAME; i++)
    st->last_y[i] = st->last_y[FRAME + i];
  {
    /* Use the evolving removed-echo estimate during adaptation too. Do not
       leave the post-filter blind until the global adapted flag is set. */
    for (i = 0; i < FRAME; i++) {
      st->last_y[FRAME + i] = in[i] - out[i];
    }
  }
}

/* Compute spectrum of estimated echo for use in an echo post-filter */
static void speex_echo_get_residual(SpeexEchoState *st, float *residual_echo) {
  int i;
  float leak2;
  int N;
  N = FFT_SIZE;

  /* Apply the Hann window. */
  for (i = 0; i < N; i++)
    st->y[i] = st->window[i] * st->last_y[i];
  /* Compute power spectrum of the echo */
  spx_fft(st->fft_table, st->y, st->Y);
  if (st->leak_estimate > .5f)
    leak2 = 1;
  else
    leak2 = 2 * st->leak_estimate;
  // Exclude the Nyquist bin from the post-filter.
  residual_echo[0] = leak2 * (st->Y[0] * st->Y[0]);
  for (i = 1; i < FRAME; i++) {
    const float re = st->Y[2 * i - 1], im = st->Y[2 * i];
    residual_echo[i] = leak2 * (re * re + im * im);
  }
}

typedef struct {
  int reference_active, open;
  float rms;
} SpeexAgcGateState;
/** Speex pre-processor state. */
typedef struct {
  FilterBank bank;
  int noise_suppress;
  int echo_suppress;
  int echo_suppress_active;
  SpeexEchoState *echo_state;
  /* DSP-related arrays */
  float frame[FFT_SIZE];  /**< Processing frame (2*ps_size) */
  float ft[FFT_SIZE];     /**< Processing frame in freq domain (2*ps_size) */
  float ps[BINS];         /**< Current power spectrum */
  float gain2[BINS];      /**< Adjusted gains */
  float gain_floor[BINS]; /**< Minimum gain allowed */
  float window[FFT_SIZE]; /**< Analysis/Synthesis window */
  float noise[BINS];      /**< Noise estimate */
  float old_ps[BINS];     /**< Power spectrum for last frame */
  float gain[BINS];       /**< Ephraim Malah gain */
  float prior[BINS];      /**< A-priori SNR */
  float post[BINS];       /**< A-posteriori SNR */
  float S[FRAME];         /**< Smoothed power spectrum */
  float Smin[FRAME];      /**< See Cohen paper */
  float Stmp[FRAME];      /**< See Cohen paper */
  int update_prob[FRAME]; /**< Probability of speech presence for noise update */
  float zeta[BINS];       /**< Smoothed a priori SNR */
  float echo_noise[BINS];
  float residual_echo[BINS];
  /* Misc */
  float inbuf[FRAME];  /**< Input buffer (overlapped analysis) */
  float outbuf[FRAME]; /**< Output buffer (for overlap and add) */
  int agc_enabled;
  float agc_level;
  float loudness_accum;
  float loudness_weight[FRAME]; /**< Perceptual loudness curve */
  float loudness;               /**< Loudness estimate */
  float agc_gain;               /**< Current AGC gain */
  float pre_agc_rms;
  SpeexAgcGateState agc_gate_state;
  float reference_rms, reference_quiet_ms, gate_above_ms, gate_below_ms, gate_release_ms;
  float gate_startup_remaining_ms;
  float max_gain;          /**< Maximum gain allowed */
  float max_increase_step; /**< Maximum increase in gain from one frame to another */
  float max_decrease_step; /**< Maximum decrease in gain from one frame to another */
  float prev_loudness;     /**< Loudness of previous frame */
  float init_max;          /**< Current gain limit during initialisation */
  int nb_adapt;            /**< Number of frames used for adaptation so far */
  int min_count;           /**< Number of frames processed so far */
  FFT *fft_lookup;         /**< Lookup table for the FFT */
} SpeexPreprocessState;

static void conj_window(float *w, int len) {
  int i;
  for (i = 0; i < len; i++) {
    float tmp;
    float x = 4.f * i / len;
    int inv = 0;
    if (x < 1.f) {
    } else if (x < (2.f)) {
      x = 2.f - x;
      inv = 1;
    } else if (x < (3.f)) {
      x = x - 2.f;
      inv = 1;
    } else {
      x = (2.f) - x + (2.f); /* 4 - x */
    }
    x = 1.271903f * x;
    tmp = (.5f - .5f * cosf(.5f * ((float) M_PI) * x)) * (.5f - .5f * cosf(.5f * ((float) M_PI) * x));
    if (inv)
      tmp = 1.f - tmp;
    w[i] = sqrtf(tmp);
  }
}

/* This function approximates the gain function
   y = gamma(1.25)^2 * M(-.25;1;-x) / sqrt(x)
   which multiplied by xi/(1+xi) is the optimal gain
   in the loudness domain ( sqrt[amplitude] )
*/
static inline float hypergeom_gain(float xx) {
  int ind;
  float integer, frac;
  float x;
  static const float table[21] = {0.82157f, 1.02017f, 1.20461f, 1.37534f, 1.53363f, 1.68092f, 1.81865f,
                                  1.94811f, 2.07038f, 2.18638f, 2.29688f, 2.40255f, 2.50391f, 2.60144f,
                                  2.69551f, 2.78647f, 2.87458f, 2.96015f, 3.04333f, 3.12431f, 3.20326f};
  x = 1.f * xx;
  integer = floorf(2.f * x);
  ind = (int) integer;
  if (ind < 0)
    return 1.f;
  if (ind > 19)
    return 1.f * (1.f + .1296f / x);
  ;
  frac = 2 * x - integer;
  return 1.f * ((1.f - frac) * table[ind] + frac * table[ind + 1]) / sqrtf(x + .0001f);
  ;
}

static inline float qcurve(float x) { return 1.f / (1.f + .15f / (1.f * x)); }
static void compute_gain_floor(int noise_suppress, int effective_echo_suppress, float *noise, float *echo,
                               float *gain_floor, int len) {
  int i;
  float echo_floor;
  float noise_floor;
  noise_floor = expf(.2302585f * noise_suppress);
  echo_floor = expf(.2302585f * effective_echo_suppress);
  /* Compute the gain floor based on different floors for the background noise and residual echo */
  for (i = 0; i < len; i++) {
    const float numerator = noise_floor * noise[i] + echo_floor * echo[i];
    const float denominator = 1.f + noise[i] + echo[i];
    gain_floor[i] = 1.f * sqrtf(numerator / denominator);
  }
}

static void preprocess_init(SpeexPreprocessState *st, const AecSpeexConfig *config) {
  int i;
  const int N = FRAME, M = NB_BANDS, sampling_rate = RATE;
  filterbank_init(&st->bank);
  conj_window(st->window, FFT_SIZE);
  st->noise_suppress = -config->noise_suppression_db;
  st->echo_suppress = -config->echo_suppress_db;
  st->echo_suppress_active = -config->echo_suppress_active_db;
  st->agc_enabled = config->agc_max_gain_db > 0;
  st->agc_level = 8192.f;
  st->max_gain = expf(.11513f * config->agc_max_gain_db);
  for (i = 0; i < N + M; i++) {
    st->noise[i] = 1.f;
    st->old_ps[i] = 1;
    st->gain[i] = 1.f;
    st->post[i] = 1;
    st->prior[i] = 1;
  }
  for (i = 0; i < N; i++)
    st->update_prob[i] = 1;
  for (i = 0; i < N; i++) {
    float ff = ((float) i) * .5f * sampling_rate / ((float) N);
    st->loudness_weight[i] = .35f - .35f * ff / 16000.f + .73f * expf(-.5f * (ff - 3800.f) * (ff - 3800.f) / 9e5f);
    if (st->loudness_weight[i] < .01f)
      st->loudness_weight[i] = .01f;
    st->loudness_weight[i] *= st->loudness_weight[i];
  }
  st->loudness = 1e-15f;
  st->agc_gain = 1.f;
  st->max_increase_step = expf(0.11513f * 12.f * FRAME / RATE);
  st->max_decrease_step = expf(-0.11513f * 40.f * FRAME / RATE);
  st->prev_loudness = 1.f;
  st->init_max = 1.f;
}

static void speex_compute_agc(SpeexPreprocessState *st, float Pframe, float *ft) {
  int i;
  int N = FRAME;
  float target_gain;
  float loudness = 1.f;
  float rate;
  {
    SpeexAgcGateState *s = &st->agc_gate_state;
    const float dt = 1000.f * FRAME / RATE;
    const int was_active = s->reference_active;
    s->rms = st->pre_agc_rms;
    if (st->reference_rms >= 200.f) {
      s->reference_active = 1;
      st->reference_quiet_ms = 0;
    } else if (s->reference_active) {
      st->reference_quiet_ms = st->reference_rms < 100.f ? st->reference_quiet_ms + dt : 0;
      if (st->reference_rms < 100.f && st->reference_quiet_ms >= 250.f)
        s->reference_active = 0;
    }
    if (!s->reference_active) {
      // No playback: ordinary AGC, including quiet near-end speech.
      s->open = 1;
      st->gate_above_ms = st->gate_below_ms = 0;
      st->gate_startup_remaining_ms = 0;
    } else {
      if (!was_active) {
        s->open = 0;
        st->gate_above_ms = st->gate_below_ms = 0;
        st->gate_release_ms = 150.f;
        st->gate_startup_remaining_ms = 200.f;
      }
      if (st->gate_startup_remaining_ms > 0) {
        // Protect the entire onset frame; preserve existing attenuation.
        // Confirmation starts afresh after the guard, not during it.
        s->open = 0;
        st->gate_above_ms = st->gate_below_ms = 0;
        st->agc_gain = MIN_VALUE(st->agc_gain, 1.f);
        st->gate_startup_remaining_ms = MAX_VALUE(0.f, st->gate_startup_remaining_ms - dt);
        for (i = 0; i < 2 * N; i++)
          ft[i] *= st->agc_gain;
        return;
      }
      if (!s->open) {
        st->gate_above_ms = s->rms >= 24.f ? st->gate_above_ms + dt : 0;
        if (s->rms >= 24.f && st->gate_above_ms >= 32.f) {
          s->open = 1;
          st->gate_below_ms = 0;
        }
      } else {
        st->gate_below_ms = s->rms < 12.f ? st->gate_below_ms + dt : 0;
        if (s->rms < 12.f && st->gate_below_ms >= 250.f) {
          s->open = 0;
          st->gate_above_ms = 0;
          st->gate_release_ms = 150.f;
        }
      }
      if (!s->open) {
        // Remove boost smoothly, preserve attenuation and never mute audio.
        if (st->agc_gain > 1.f) {
          if (st->gate_release_ms <= dt)
            st->agc_gain = 1.f;
          else
            st->agc_gain += (1.f - st->agc_gain) * dt / st->gate_release_ms;
        }
        st->gate_release_ms = MAX_VALUE(0.f, st->gate_release_ms - dt);
        for (i = 0; i < 2 * N; i++)
          ft[i] *= st->agc_gain;
        return;  // Do not learn a loudness target from residual echo.
      }
    }
  }
  for (i = 2; i < N; i++) {
    loudness += 2.f * N * st->ps[i] * st->loudness_weight[i];
  }
  loudness = sqrtf(loudness);
  if (Pframe > .3f) {
    rate = .03f * Pframe * Pframe;
    const float scaled_loudness = .001f * loudness;
    const float scaled_loudness2 = scaled_loudness * scaled_loudness;
    st->loudness = (1.f - rate) * st->loudness + rate * scaled_loudness2 * scaled_loudness2 * scaled_loudness;
    st->loudness_accum = (1.f - rate) * st->loudness_accum + rate;
    if (st->init_max < st->max_gain && st->nb_adapt > 20)
      st->init_max *= 1.f + .1f * Pframe * Pframe;
  }
  target_gain = .001f * st->agc_level * powf(st->loudness / (1e-4f + st->loudness_accum), -1.0f / 5.f);
  if ((Pframe > .5f && st->nb_adapt > 20) || target_gain < st->agc_gain) {
    const float increase_limit = st->max_increase_step * st->agc_gain;
    const float decrease_limit = st->max_decrease_step * st->agc_gain;
    if (target_gain > increase_limit)
      target_gain = increase_limit;
    if (target_gain < decrease_limit && loudness < 10.f * st->prev_loudness)
      target_gain = decrease_limit;
    if (target_gain > st->max_gain)
      target_gain = st->max_gain;
    if (target_gain > st->init_max)
      target_gain = st->init_max;
    st->agc_gain = target_gain;
  }
  for (i = 0; i < 2 * N; i++)
    ft[i] *= st->agc_gain;
  st->prev_loudness = loudness;
}

static void preprocess_analysis(SpeexPreprocessState *st, int16_t *x) {
  int i;
  int N = FRAME;

  float *ps = st->ps;
  /* 'Build' input frame */
  for (i = 0; i < FRAME; i++)
    st->frame[i] = st->inbuf[i];
  for (i = 0; i < FRAME; i++)
    st->frame[FRAME + i] = x[i];
  /* Update inbuf */
  for (i = 0; i < FRAME; i++)
    st->inbuf[i] = x[i];
  /* Windowing */
  for (i = 0; i < 2 * N; i++)
    st->frame[i] = st->frame[i] * st->window[i];
  /* Perform FFT */
  spx_fft(st->fft_lookup, st->frame, st->ft);
  /* Power spectrum */
  ps[0] = st->ft[0] * st->ft[0];
  for (i = 1; i < N; i++)
    ps[i] = st->ft[2 * i - 1] * st->ft[2 * i - 1] + st->ft[2 * i] * st->ft[2 * i];
  filterbank_compute_bank32(&st->bank, ps, ps + N);
}

static void update_noise_prob(SpeexPreprocessState *st) {
  int i;
  int min_range;
  int N = FRAME;
  for (i = 1; i < N - 1; i++)
    st->S[i] = .8f * st->S[i] + .05f * st->ps[i - 1] + .1f * st->ps[i] + .05f * st->ps[i + 1];
  st->S[0] = .8f * st->S[0] + .2f * st->ps[0];
  st->S[N - 1] = .8f * st->S[N - 1] + .2f * st->ps[N - 1];
  if (st->nb_adapt < 100)
    min_range = 15;
  else if (st->nb_adapt < 1000)
    min_range = 50;
  else if (st->nb_adapt < 10000)
    min_range = 150;
  else
    min_range = 300;
  if (st->min_count > min_range) {
    st->min_count = 0;
    for (i = 0; i < N; i++) {
      st->Smin[i] = MIN_VALUE(st->Stmp[i], st->S[i]);
      st->Stmp[i] = st->S[i];
      st->update_prob[i] = .4f * st->S[i] > st->Smin[i];
    }
  } else {
    for (i = 0; i < N; i++) {
      if (st->nb_adapt == 1)
        st->Smin[i] = st->Stmp[i] = 0;
      else {
        st->Smin[i] = MIN_VALUE(st->Smin[i], st->S[i]);
        st->Stmp[i] = MIN_VALUE(st->Stmp[i], st->S[i]);
      }
      st->update_prob[i] = .4f * st->S[i] > st->Smin[i];
    }
  }
}

static void speex_preprocess_run(SpeexPreprocessState *st, int16_t *x) {
  int i;
  int M;
  int N = FRAME;

  float *ps = st->ps;
  float Zframe;
  float Pframe;
  float beta, beta_1;
  float effective_echo_suppress;
  st->nb_adapt++;
  if (st->nb_adapt > 20000)
    st->nb_adapt = 20000;
  st->min_count++;
  beta = MAX_VALUE(.03f, 1.f / (st->nb_adapt));
  beta_1 = 1.f - beta;
  M = NB_BANDS;
  /* Estimate residual echo. */
  speex_echo_get_residual(st->echo_state, st->residual_echo);
  /* If there are NaNs or ridiculous values, it'll show up in the DC and we just reset everything to zero */
  if (!(st->residual_echo[0] >= 0 && st->residual_echo[0] < N * 1e9f)) {
    for (i = 0; i < N; i++)
      st->residual_echo[i] = 0;
  }
  for (i = 0; i < N; i++)
    st->echo_noise[i] = MAX_VALUE(.6f * st->echo_noise[i], st->residual_echo[i]);
  filterbank_compute_bank32(&st->bank, st->echo_noise, st->echo_noise + N);
  preprocess_analysis(st, x);
  update_noise_prob(st);
  /* Update the noise estimate for the frequencies where it can be */
  for (i = 0; i < N; i++) {
    if (!st->update_prob[i] || st->ps[i] < st->noise[i])
      st->noise[i] = MAX_VALUE(0, beta_1 * st->noise[i] + beta * st->ps[i]);
  }
  filterbank_compute_bank32(&st->bank, st->noise, st->noise + N);
  /* Special case for first frame */
  if (st->nb_adapt == 1)
    for (i = 0; i < N + M; i++)
      st->old_ps[i] = ps[i];
  /* Compute a posteriori SNR */
  /* Share the noise reciprocal for the two SNR ratios. The adaptation
     ratio has a different denominator and must remain bounded by one. */
  for (i = 0; i < N + M; i++) {
    const float tot_noise = 1.f + st->noise[i] + st->echo_noise[i];
    const float inv_noise = 1.f / tot_noise;
    const float old_ratio = st->old_ps[i] * inv_noise;
    const float post = MIN_VALUE(ps[i] * inv_noise - 1.f, 100.f);
    const float adaptation_ratio = st->old_ps[i] / (st->old_ps[i] + tot_noise);
    const float gamma = .1f + .89f * adaptation_ratio * adaptation_ratio;
    st->post[i] = post;
    st->prior[i] = MIN_VALUE(gamma * MAX_VALUE(0.f, post) + (1.f - gamma) * old_ratio, 100.f);
  }

  /* Recursive average of the a priori SNR. A bit smoothed for the psd components */
  st->zeta[0] = (.7f) * (st->zeta[0]) + (.3f) * (st->prior[0]);
  for (i = 1; i < N - 1; i++)
    st->zeta[i] =
        (.7f) * (st->zeta[i]) + (.15f) * (st->prior[i]) + (.075f) * (st->prior[i - 1]) + (.075f) * (st->prior[i + 1]);
  for (i = N - 1; i < N + M; i++)
    st->zeta[i] = (.7f) * (st->zeta[i]) + (.3f) * (st->prior[i]);
  /* Speech probability of presence for the entire frame is based on the average filterbank a priori SNR */
  Zframe = 0;
  for (i = N; i < N + M; i++)
    Zframe = Zframe + st->zeta[i];
  Pframe = .1f + .899f * qcurve((Zframe) / ((float) NB_BANDS));
  effective_echo_suppress = (1.f - Pframe) * st->echo_suppress + Pframe * st->echo_suppress_active;
  compute_gain_floor(st->noise_suppress, effective_echo_suppress, st->noise + N, st->echo_noise + N, st->gain_floor + N,
                     M);
  /* Estimate speech presence and gain in each Bark band. */
  for (i = N; i < N + M; i++) {
    /* See EM and Cohen papers*/
    float theta;
    /* Gain from hypergeometric function */
    float MM;
    /* Wiener filter gain */
    float prior_ratio;
    /* A priori probability of speech presence based on Bark sub-band alone */
    float P1;
    /* Speech absence a priori probability (considering sub-band and frame) */
    float q;
    prior_ratio = st->prior[i] / (st->prior[i] + 1);
    theta = prior_ratio * (1.f + st->post[i]);
    MM = hypergeom_gain(theta);
    /* Gain with bound */
    st->gain[i] = MIN_VALUE(1.f, prior_ratio * MM);
    /* Save old Bark power spectrum */
    st->old_ps[i] = .2f * st->old_ps[i] + .8f * (st->gain[i] * st->gain[i]) * ps[i];
    P1 = .199f + .8f * qcurve(st->zeta[i]);
    q = 1.f - Pframe * P1;
    st->gain2[i] = 1.f / (1.f + q / (1.f - q) * (1.f + st->prior[i]) * expf(-theta));
  }
  /* Compute the expensive nonlinear estimator once per Bark band, then use
   * the filterbank weights to interpolate it across the FFT bins. */
  {
    for (i = N; i < N + M; i++) {
      float tmp;
      float p = st->gain2[i];
      st->gain[i] = MAX_VALUE(st->gain[i], st->gain_floor[i]);
      tmp = p * sqrtf(st->gain[i]) + (1.f - p) * sqrtf(st->gain_floor[i]);
      st->gain2[i] = tmp * tmp;
    }
    filterbank_compute_psd16(&st->bank, st->gain2 + N, st->gain2);
  }
  /* Apply computed gain */
  for (i = 1; i < N - 1; i += 2) {
    st->ft[2 * i - 1] = st->gain2[i] * st->ft[2 * i - 1];
    st->ft[2 * i] = st->gain2[i] * st->ft[2 * i];
    st->ft[2 * i + 1] = st->gain2[i + 1] * st->ft[2 * i + 1];
    st->ft[2 * i + 2] = st->gain2[i + 1] * st->ft[2 * i + 2];
  }
  for (; i < N; i++) {
    st->ft[2 * i - 1] = st->gain2[i] * st->ft[2 * i - 1];
    st->ft[2 * i] = st->gain2[i] * st->ft[2 * i];
  }
  st->ft[0] = st->gain2[0] * st->ft[0];
  st->ft[2 * N - 1] = st->gain2[N - 1] * st->ft[2 * N - 1];
  if (st->agc_enabled) {
    float energy = st->ft[0] * st->ft[0] + st->ft[2 * N - 1] * st->ft[2 * N - 1];
    for (i = 1; i < 2 * N - 1; i++)
      energy += 2.f * st->ft[i] * st->ft[i];
    st->pre_agc_rms = sqrtf(energy);
  }
  if (st->agc_enabled)
    speex_compute_agc(st, Pframe, st->ft);
  /* Inverse FFT with 1/N scaling */
  spx_ifft(st->fft_lookup, st->ft, st->frame);
  if (st->agc_enabled) {
    float max_sample = 0;
    for (i = 0; i < 2 * N; i++) {
      const float magnitude = fabsf(st->frame[i]);
      if (magnitude > max_sample)
        max_sample = magnitude;
    }
    if (max_sample > 28000.f) {
      float damp = 28000.f / max_sample;
      for (i = 0; i < 2 * N; i++)
        st->frame[i] *= damp;
    }
  }
  /* Synthesis window (for WOLA) */
  for (i = 0; i < 2 * N - 3; i += 4) {
    st->frame[i] *= st->window[i];
    st->frame[i + 1] *= st->window[i + 1];
    st->frame[i + 2] *= st->window[i + 2];
    st->frame[i + 3] *= st->window[i + 3];
  }
  for (; i < 2 * N; i++)
    st->frame[i] *= st->window[i];
  /* Perform overlap and add */
  for (i = 0; i < FRAME; i++)
    x[i] = spx_word2int(st->outbuf[i] + st->frame[i]);
  /* Update outbuf */
  memcpy(st->outbuf, st->frame + FRAME, FRAME * sizeof(*st->outbuf));
}

struct AecSpeexState {
  FFT fft;
  SpeexEchoState echo;
  SpeexPreprocessState pre;
};

// Leave space for the audio task, Wi-Fi and other internal-only allocations.
static void *allocate_zeroed(size_t size, int prefer_internal) {
  const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  void *p = NULL;
  if (prefer_internal && heap_caps_get_free_size(caps) >= size + 96 * 1024)
    p = heap_caps_aligned_calloc(16, 1, size, caps);
  if (p == NULL)
    p = heap_caps_aligned_calloc(16, 1, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p;
}

static size_t filter_bytes(const SpeexEchoState *echo) { return (3 * echo->M + 1) * FFT_SIZE * sizeof(float); }

AecSpeexMemory aec_speex_memory(const AecSpeexState *state) {
  const size_t filter = filter_bytes(&state->echo);
  const size_t internal =
      (esp_ptr_internal(state) ? sizeof(*state) : 0) + (esp_ptr_internal(state->echo.X) ? filter : 0);
  return (AecSpeexMemory) {internal, sizeof(*state) + filter - internal};
}

AecSpeexState *aec_speex_create(const AecSpeexConfig *config) {
  if (config->filter_length < FRAME || config->filter_length > MAX_PARTITIONS * FRAME ||
      config->filter_length % FRAME != 0)
    return NULL;
  // ESP-DSP owns the shared transform tables. Other components may also use them.
  const esp_err_t err = dsps_fft4r_init_fc32(NULL, 1024);
  if ((err != ESP_OK && err != ESP_ERR_DSP_REINITIALIZED) || dsps_fft4r_w_table_size < 2 * FRAME)
    return NULL;
  AecSpeexState *st = allocate_zeroed(sizeof(*st), 1);
  if (st == NULL)
    return NULL;
  SpeexEchoState *echo = &st->echo;
  echo->M = config->filter_length / FRAME;

  // Keep all three arrays together. Large filters never compete for internal RAM.
  echo->X = allocate_zeroed(filter_bytes(echo), config->filter_length <= 1024);
  if (echo->X == NULL) {
    aec_speex_destroy(st);
    return NULL;
  }
  echo->W = echo->X + (echo->M + 1) * FFT_SIZE;
  echo->foreground = echo->W + echo->M * FFT_SIZE;
  fft_init(&st->fft);
  echo->fft_table = &st->fft;
  echo_init(echo);
  st->pre.echo_state = echo;
  st->pre.fft_lookup = &st->fft;
  preprocess_init(&st->pre, config);
  return st;
}

#ifdef USE_HOST
void aec_speex_test_round_trip(AecSpeexState *state, float *data) {
  float spectrum[FFT_SIZE];
  spx_fft(&state->fft, data, spectrum);
  spx_ifft(&state->fft, spectrum, data);
}
#endif

void aec_speex_destroy(AecSpeexState *state) {
  if (state == NULL)
    return;
  heap_caps_free(state->echo.X);
  heap_caps_free(state);
}

void aec_speex_process(AecSpeexState *state, const int16_t *mic, const int16_t *reference, int16_t *output) {
  if (state->pre.agc_enabled) {
    float energy = 0;
    for (int i = 0; i < FRAME; i++)
      energy += ((float) reference[i]) * reference[i];
    state->pre.reference_rms = sqrtf(energy / FRAME);
  }
  speex_echo_cancellation(&state->echo, mic, reference, output);
  speex_preprocess_run(&state->pre, output);
}

#endif
