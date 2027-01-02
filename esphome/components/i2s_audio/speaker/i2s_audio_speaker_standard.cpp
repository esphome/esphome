#include "i2s_audio_speaker_standard.h"

#ifdef USE_ESP32

#include <driver/i2s_std.h>
#include <hal/dma_types.h>

#include "esphome/components/audio/audio.h"
#include "esphome/components/audio/audio_transfer_buffer.h"

#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include "esp_timer.h"

// esp-audio-libs
#include <pcm_convert.h>

namespace esphome::i2s_audio {

ESPHOME_LOG_TAG(TAG, "i2s_audio.speaker.std");

// Set by codegen: a shorter queue when code runs from PSRAM, as flash writes then do not stall the speaker task
static constexpr uint32_t DMA_BUFFER_DURATION_MS = I2S_AUDIO_SPEAKER_DMA_BUFFER_DURATION_MS;
static constexpr size_t DMA_BUFFERS_COUNT = I2S_AUDIO_SPEAKER_DMA_BUFFERS_COUNT;
// ESP-IDF clamps each DMA descriptor to this many bytes when allocating the channel (see i2s_get_buf_size in
// the I2S driver). Mirror its target-dependent selection so the requested dma_frame_num stays in range; the
// speaker task reads the size actually allocated back from the driver rather than relying on this value.
#if SOC_CACHE_INTERNAL_MEM_VIA_L1CACHE
static constexpr size_t I2S_DMA_BUFFER_MAX_SIZE = DMA_DESCRIPTOR_BUFFER_MAX_SIZE_64B_ALIGNED;
#else
static constexpr size_t I2S_DMA_BUFFER_MAX_SIZE = DMA_DESCRIPTOR_BUFFER_MAX_SIZE_4B_ALIGNED;
#endif
// Sized to comfortably absorb scheduling jitter: at most DMA_BUFFERS_COUNT events can be in flight,
// doubled so that a transient backlog never overruns the queue (which would desync the lockstep
// invariant between i2s_event_queue_ and write_records_queue_).
static constexpr size_t I2S_EVENT_QUEUE_COUNT = DMA_BUFFERS_COUNT * 2;
// ESPHome's writers block for at most 50 ms
static constexpr uint32_t WRITER_FINISH_WAIT_MS = 50;
// Generous timeout for ``i2s_channel_write`` blocking. A buffer frees roughly every
// DMA_BUFFER_DURATION_MS, so a multiple of that gives plenty of slack against scheduling jitter
// without masking real failures.
static constexpr TickType_t WRITE_TIMEOUT_TICKS = pdMS_TO_TICKS(DMA_BUFFER_DURATION_MS * (DMA_BUFFERS_COUNT + 1));

// Requested frames per DMA buffer for the given stream, clamped so the byte size stays within the ESP-IDF
// maximum DMA descriptor size. This is only the value handed to the channel config: ESP-IDF may still adjust
// it (e.g. cache-line rounding on some targets), so the speaker task reads the size actually allocated back
// from the driver instead of assuming this value. Clamping here keeps the request in range and avoids a
// noisy ESP-IDF "dma frame num is out of dma buffer size" warning at high sample rates or bit depths.
static uint32_t dma_buffer_frames(const audio::AudioStreamInfo &stream_info, uint32_t frame_multiple) {
  const uint32_t frames_from_duration = stream_info.ms_to_frames(DMA_BUFFER_DURATION_MS);
  const uint32_t max_frames = I2S_DMA_BUFFER_MAX_SIZE / stream_info.frames_to_bytes(1);
  return (std::min(frames_from_duration, max_frames) / frame_multiple) * frame_multiple;
}

size_t I2SAudioSpeaker::play(const uint8_t *data, size_t length, TickType_t ticks_to_wait) {
  if (this->is_failed()) {
    ESP_LOGE(TAG, "Setup failed; cannot play audio");
    return 0;
  }

  if (!this->is_running() && this->state_ != speaker::STATE_STARTING) {
    this->start();
  }

  if (!this->is_running()) {
    // Unable to write data to a running speaker, so delay the max amount of time so it can get ready
    vTaskDelay(ticks_to_wait);
    ticks_to_wait = 0;
  }

  size_t bytes_written = 0;
  if (this->is_running()) {
    std::shared_ptr<ring_buffer::RingBuffer> temp_ring_buffer = this->lock_ring_buffer_();
    if (temp_ring_buffer != nullptr && this->write_gate_.begin_write()) {
      // The weak_ptr locks successfully only while the speaker task owns the ring buffer, so it is safe to write
      bytes_written = temp_ring_buffer->write_without_replacement((void *) data, length, ticks_to_wait);
      this->write_gate_.end_write();
    } else {
      // The task has ended but the main loop has not marked the speaker stopped yet; wait so a caller
      // that retries at once does not starve the loop
      vTaskDelay(ticks_to_wait);
    }
  }

  return bytes_written;
}

void I2SAudioSpeaker::dump_config() {
  I2SAudioSpeakerBase::dump_config();
  const char *fmt_str;
  switch (this->i2s_comm_fmt_) {
    case I2SCommFmt::PCM:
      fmt_str = "pcm";
      break;
    case I2SCommFmt::MSB:
      fmt_str = "msb";
      break;
    default:
      fmt_str = "std";
      break;
  }
  ESP_LOGCONFIG(TAG, "  Communication format: %s", fmt_str);
  if (this->slot_bit_width_ != I2S_SLOT_BIT_WIDTH_AUTO) {
    // The width of each I2S slot. Wider streams are narrowed to it. Narrower streams are padded into the slot by
    // the peripheral, except on the original ESP32, where they are widened to it.
    ESP_LOGCONFIG(TAG, "  Slot bit width: %u", (unsigned) static_cast<uint32_t>(this->slot_bit_width_));
  }
}

void I2SAudioSpeaker::run_speaker_task() {
  xEventGroupSetBits(this->event_group_, SpeakerEventGroupBits::TASK_STARTING);
  // Stale records from the previous run would pair with the wrong DMA events
  xQueueReset(this->i2s_event_queue_);
  xQueueReset(this->write_records_queue_);
  this->clear_lockstep_errors_();

  const uint32_t dma_buffers_duration_ms = DMA_BUFFER_DURATION_MS * DMA_BUFFERS_COUNT;
  // Ensure ring buffer duration is at least the duration of all DMA buffers
  const uint32_t ring_buffer_duration = std::max(dma_buffers_duration_ms, this->buffer_duration_ms_);

  // The ring buffer holds input-format audio (what play() receives), so size it from the input stream info.
  const size_t bytes_per_frame = this->current_stream_info_.frames_to_bytes(1);
  // Hand over whole ESP32 mono sample pairs so writes stay word-aligned
  const size_t source_alignment = bytes_per_frame * dma_frame_multiple(this->output_stream_info_);
  const bool pair_aligned = source_alignment > bytes_per_frame;
  // Round the ring buffer size down to a multiple of source_alignment so the wrap boundary avoids splices.
  const size_t ring_buffer_size =
      (this->current_stream_info_.ms_to_bytes(ring_buffer_duration) / source_alignment) * source_alignment;

  // Per-frame byte widths and whether the task must convert the bit depth before writing to the I2S peripheral.
  const uint8_t channels = this->current_stream_info_.get_channels();
  const uint8_t input_bytes_per_sample = this->current_stream_info_.get_bits_per_sample() / 8;
  const uint8_t output_bytes_per_sample = this->output_stream_info_.get_bits_per_sample() / 8;
  const bool narrowing = input_bytes_per_sample > output_bytes_per_sample;
#ifdef USE_ESP32_VARIANT_ESP32
  const bool widening = input_bytes_per_sample < output_bytes_per_sample;
#endif

  // ESP-IDF may allocate smaller (or cache-line-rounded) DMA buffers than dma_buffer_frames() requested: it
  // clamps each descriptor to the max DMA descriptor size and, on targets that route internal memory through
  // the L1 cache (e.g. ESP32-P4), rounds the buffer to the cache line. Read the size the driver actually
  // allocated so preload, silence padding, and the write/event lockstep all match it exactly. The channel is
  // in the READY state here because start_i2s_driver() initialized it before this task was created.
  size_t dma_buffer_bytes;
  i2s_chan_info_t chan_info;
  if (i2s_channel_get_info(this->tx_handle_, &chan_info) == ESP_OK && chan_info.total_dma_buf_size > 0) {
    // total_dma_buf_size spans all DMA_BUFFERS_COUNT descriptors and is an exact multiple of the count.
    dma_buffer_bytes = chan_info.total_dma_buf_size / DMA_BUFFERS_COUNT;
  } else {
    // Should not happen for a READY channel; fall back to the requested size.
    dma_buffer_bytes = this->output_stream_info_.frames_to_bytes(
        dma_buffer_frames(this->output_stream_info_, dma_frame_multiple(this->output_stream_info_)));
  }
  // dma_buffer_bytes counts output-format bytes; convert with the output stream info.
  const uint32_t frames_per_dma_buffer = this->output_stream_info_.bytes_to_frames(dma_buffer_bytes);
  // Soft cap for each source read: enough input-format bytes to fill one DMA buffer's worth of frames.
  const size_t dma_buffer_input_bytes = this->current_stream_info_.frames_to_bytes(frames_per_dma_buffer);

  bool successful_setup = false;

  std::unique_ptr<audio::RingBufferAudioSource> audio_source;

  // Assembles a DMA buffer that cannot be written straight from the ring buffer, so it still goes out in one write
  RAMAllocator<uint8_t> staging_allocator(RAMAllocator<uint8_t>::PREFER_INTERNAL);
  uint8_t *staging_buffer = staging_allocator.allocate(dma_buffer_bytes);
  // Staging bytes that may be non-zero; everything past them is silence
  size_t staging_dirty_bytes = 0;

  if (staging_buffer != nullptr) {
    memset(staging_buffer, 0, dma_buffer_bytes);

    std::shared_ptr<ring_buffer::RingBuffer> temp_ring_buffer =
        ring_buffer::RingBuffer::create(ring_buffer_size, source_alignment);
    audio_source = audio::RingBufferAudioSource::create(temp_ring_buffer, dma_buffer_input_bytes,
                                                        static_cast<uint8_t>(source_alignment));

    if (audio_source != nullptr) {
      // audio_source is nullptr if the ring buffer fails to allocate
      // A stop before this start exits the task anyway; one during it is kept
      this->write_gate_.forget_stops();
      this->write_gate_.open();
      this->set_ring_buffer_(temp_ring_buffer);
      successful_setup = true;
    }
  }

  // Preload every DMA descriptor with silence and push a matching zero-real-frames record per buffer, so every
  // on_sent event has a write record from the start. Runs with the channel disabled: at startup and after a resync.
  auto preload_silence = [&]() -> bool {
    memset(staging_buffer, 0, staging_dirty_bytes);
    staging_dirty_bytes = 0;
    for (size_t i = 0; i < DMA_BUFFERS_COUNT; i++) {
      size_t bytes_loaded = 0;
      esp_err_t err = i2s_channel_preload_data(this->tx_handle_, staging_buffer, dma_buffer_bytes, &bytes_loaded);
      if (err != ESP_OK || bytes_loaded != dma_buffer_bytes) {
        ESP_LOGV(TAG, "Failed to preload silence into DMA buffer %u (err=%d, loaded=%u)", (unsigned) i, (int) err,
                 (unsigned) bytes_loaded);
        return false;
      }
      uint32_t zero_real_frames = 0;
      if (xQueueSend(this->write_records_queue_, &zero_real_frames, 0) != pdTRUE) {
        // Should never happen: the queue was just reset and is sized for DMA_BUFFERS_COUNT * 2 entries.
        ESP_LOGV(TAG, "Failed to push preload write record");
        return false;
      }
    }
    return true;
  };

  if (successful_setup) {
    successful_setup = preload_silence();
  }

  if (successful_setup) {
    // Register the on_sent callback BEFORE enabling the channel so the very first transmitted buffer
    // generates a queued event that pairs with the first preloaded silence record.
    const i2s_event_callbacks_t callbacks = {.on_sent = i2s_on_sent_cb};
    i2s_channel_register_event_callback(this->tx_handle_, &callbacks, this);

    if (i2s_channel_enable(this->tx_handle_) != ESP_OK) {
      ESP_LOGV(TAG, "Failed to enable I2S channel");
      successful_setup = false;
    }
  }

  if (!successful_setup) {
    xEventGroupSetBits(this->event_group_, SpeakerEventGroupBits::ERR_ESP_NO_MEM);
  } else {
    bool stop_gracefully = false;
    // Number of records currently in ``write_records_queue_`` that carry real audio. Used by graceful
    // stop to wait until every real-audio buffer has been confirmed played by an ISR event.
    uint32_t pending_real_buffers = 0;
    uint32_t last_data_received_time = millis();
    bool resync_needed = false;
    // Real frames consumed from the ring buffer that never reached a write record
    uint32_t unrecorded_frames = 0;

    xEventGroupSetBits(this->event_group_, SpeakerEventGroupBits::TASK_RUNNING);

    // Main speaker task loop. Continues while:
    // - Paused, OR
    // - No timeout configured, OR
    // - Timeout hasn't elapsed since last data, OR
    // - play() is adding audio or some is still buffered
    //
    // Always-fill model: every iteration writes exactly one DMA buffer's worth, mixing real audio
    // and silence padding as needed. The blocking ``i2s_channel_write`` paces the loop at the DMA
    // consumption rate, and every buffer write is matched 1:1 with a record on ``write_records_queue_``.
    //
    // While paused, the real-audio fill is skipped and the entire DMA buffer is filled with silence;
    // the same blocking ``i2s_channel_write`` provides natural pacing (one buffer per ~DMA_BUFFER_DURATION_MS),
    // so the lockstep invariant is preserved without burning CPU.
    while (this->pause_state_ || !this->timeout_.has_value() ||
           (millis() - last_data_received_time) <= this->timeout_.value() || !this->close_if_drained_(*audio_source)) {
      uint32_t event_group_bits = xEventGroupGetBits(this->event_group_);

      if (event_group_bits & SpeakerEventGroupBits::COMMAND_STOP) {
        xEventGroupClearBits(this->event_group_, SpeakerEventGroupBits::COMMAND_STOP);
        ESP_LOGV(TAG, "Exiting: COMMAND_STOP received");
        break;
      }
      if (event_group_bits & SpeakerEventGroupBits::COMMAND_STOP_GRACEFULLY) {
        xEventGroupClearBits(this->event_group_, SpeakerEventGroupBits::COMMAND_STOP_GRACEFULLY);
        stop_gracefully = true;
      }

      if (this->audio_stream_info_ != this->current_stream_info_) {
        // Audio stream info changed, stop the speaker task so it will restart with the proper settings.
        ESP_LOGV(TAG, "Exiting: stream info changed");
        break;
      }

      if (this->take_lockstep_error_()) {
        resync_needed = true;
      }
      if (resync_needed) {
        // Rebuild the lockstep in place; the ring buffer keeps accepting audio throughout
        const bool resynced = this->resync_lockstep_(unrecorded_frames, preload_silence);
        unrecorded_frames = 0;
        pending_real_buffers = 0;
        resync_needed = false;
        if (!resynced) {
          ESP_LOGE(TAG, "DMA lockstep resync failed, restarting speaker task");
          break;
        }
      }

      // Drain ISR-stamped completion events. Each event corresponds 1:1 with a write_records_queue_
      // entry by construction (preloaded records at startup, plus exactly one record pushed per
      // iteration alongside exactly one DMA-buffer-sized write).
      int64_t write_timestamp;
      bool lockstep_broken = false;
      // Records leave before their events, so the ISR's depth check can only err towards a false alarm
      while (xQueuePeek(this->i2s_event_queue_, &write_timestamp, 0)) {
        uint32_t real_frames = 0;
        if (xQueueReceive(this->write_records_queue_, &real_frames, 0) != pdTRUE) {
          // Should never happen: would indicate the lockstep invariant is broken.
          ESP_LOGE(TAG, "Event without matching write record, resyncing DMA lockstep");
          lockstep_broken = true;
          break;
        }
        xQueueReceive(this->i2s_event_queue_, &write_timestamp, 0);
        if (real_frames > 0) {
          pending_real_buffers--;
          // Real audio is packed at the start of each DMA buffer with any silence padding on the
          // tail, so the real audio finished playing earlier than the buffer-completion timestamp
          // by the duration of the trailing zeros.
          const uint32_t silence_frames = frames_per_dma_buffer - real_frames;
          const int64_t adjusted_ts =
              write_timestamp - this->current_stream_info_.frames_to_microseconds(silence_frames);
          this->audio_output_callback_(real_frames, adjusted_ts);
        }
      }
      if (lockstep_broken) {
        resync_needed = true;
        continue;
      }

      // Graceful stop: exit only after every real-audio buffer we submitted has been confirmed played
      // and the gate closes with nothing buffered, so a write racing the stop is played or refused
      if (stop_gracefully && pending_real_buffers == 0 && this->close_if_drained_(*audio_source)) {
        ESP_LOGV(TAG, "Exiting: graceful stop complete");
        break;
      }

      // Compose exactly one DMA buffer and hand it to the driver in a single write. ESP-IDF drops a part-filled buffer
      // when a later write starts while it is nearly out of free buffers, which would split this buffer across two
      // and shift the lockstep unnoticed. A full buffer of source audio that needs no widening is written straight
      // from the ring buffer; anything else is assembled in the staging buffer, padded with silence.
      size_t staged_bytes = 0;
      uint32_t real_frames_total = 0;
      bool written_direct = false;
      size_t bw = 0;

      const bool idle = this->leave_idle_if_needed_(event_group_bits, *audio_source);

      if (!this->pause_state_ && !idle) {
        while (staged_bytes < dma_buffer_bytes) {
          size_t bytes_read = audio_source->fill(pdMS_TO_TICKS(DMA_BUFFER_DURATION_MS) / 2);
          if (bytes_read > 0) {
            // Apply volume at the input bit depth, before any narrowing, so the full precision is scaled.
            uint8_t *new_data = audio_source->mutable_data() + audio_source->available() - bytes_read;
            this->apply_software_volume_(new_data, bytes_read);
          }

          // Convert as many whole frames as fit in the remaining DMA space, bounded by what the source
          // currently exposes. Frame counts are shared between input and output; only the byte widths differ.
          uint32_t frames_available = this->current_stream_info_.bytes_to_frames(audio_source->available());
          const uint32_t frames_room = this->output_stream_info_.bytes_to_frames(dma_buffer_bytes - staged_bytes);
          uint32_t padding_frames = 0;
          if (pair_aligned && frames_available == 0 && frames_room >= 2 && !audio_source->has_buffered_data()) {
            // Silence padding follows, so write a held half pair now with a silent partner rather than strand it.
            // Only the real frame is reported as played.
            const size_t real_bytes = audio_source->expose_padded_partial(bytes_per_frame);
            if (real_bytes > 0) {
              this->apply_software_volume_(audio_source->mutable_data(), real_bytes);
              frames_available = this->current_stream_info_.bytes_to_frames(audio_source->available());
              padding_frames = frames_available - this->current_stream_info_.bytes_to_frames(real_bytes);
            }
          }
          const uint32_t frames_to_write = std::min(frames_available, frames_room);
          if (frames_to_write == 0) {
            // Ring buffer has nothing more to hand over right now; the rest of this DMA buffer is silence.
            break;
          }

          const size_t input_bytes = this->current_stream_info_.frames_to_bytes(frames_to_write);
          const size_t output_bytes = this->output_stream_info_.frames_to_bytes(frames_to_write);

          uint8_t *chunk = audio_source->mutable_data();
          bool direct = staged_bytes == 0 && output_bytes == dma_buffer_bytes;
#ifdef USE_ESP32_VARIANT_ESP32
          direct = direct && !widening;
#endif
          if (direct) {
            if (narrowing) {
              // Narrow the bit depth in place: output exactly aliases input with the same channel count and a
              // smaller width, which copy_frames handles as a single forward pass. Only the frames about to be
              // consumed are overwritten, so any unprocessed tail stays intact for the next iteration.
              esp_audio_libs::pcm_convert::copy_frames(chunk, chunk, input_bytes_per_sample, channels,
                                                       output_bytes_per_sample, channels, frames_to_write);
            }
            this->swap_esp32_mono_samples_(chunk, output_bytes);
            i2s_channel_write(this->tx_handle_, chunk, output_bytes, &bw, WRITE_TIMEOUT_TICKS);
            written_direct = true;
          } else {
            uint8_t *staged = staging_buffer + staged_bytes;
            if (input_bytes_per_sample == output_bytes_per_sample) {
              memcpy(staged, chunk, output_bytes);
            } else {
              esp_audio_libs::pcm_convert::copy_frames(chunk, staged, input_bytes_per_sample, channels,
                                                       output_bytes_per_sample, channels, frames_to_write);
            }
            this->swap_esp32_mono_samples_(staged, output_bytes);
            staged_bytes += output_bytes;
          }
          audio_source->consume(input_bytes);
          real_frames_total += frames_to_write - padding_frames;
          if (written_direct || padding_frames > 0) {
            // A padded pair means the source was already empty; skip waiting on another fill()
            break;
          }
        }
        if (real_frames_total > 0) {
          last_data_received_time = millis();
        }
      }

      if (!written_direct) {
        // Silence past the audio: zero only what an earlier buffer left there
        if (staging_dirty_bytes > staged_bytes) {
          memset(staging_buffer + staged_bytes, 0, staging_dirty_bytes - staged_bytes);
        }
        staging_dirty_bytes = staged_bytes;
        i2s_channel_write(this->tx_handle_, staging_buffer, dma_buffer_bytes, &bw, WRITE_TIMEOUT_TICKS);
      }
      if (bw != dma_buffer_bytes) {
        // A short write breaks DMA descriptor alignment for every subsequent event.
        ESP_LOGE(TAG, "Partial DMA write (%u of %u bytes), resyncing DMA lockstep", (unsigned) bw,
                 (unsigned) dma_buffer_bytes);
        unrecorded_frames += real_frames_total;
        resync_needed = true;
        continue;
      }

      // Push the matching write record. Capacity headroom in I2S_EVENT_QUEUE_COUNT guarantees this
      // succeeds even with a transient backlog of unprocessed events; if it ever fails the lockstep
      // invariant is broken and every subsequent timestamp would be silently wrong, so rebuild it.
      if (xQueueSend(this->write_records_queue_, &real_frames_total, 0) != pdTRUE) {
        ESP_LOGE(TAG, "Write records queue full, resyncing DMA lockstep");
        unrecorded_frames += real_frames_total;
        resync_needed = true;
        continue;
      }
      if (real_frames_total > 0) {
        pending_real_buffers++;
      }

      // A finishing speaker stops instead of going idle
      if (!idle && !stop_gracefully) {
        this->enter_idle_if_drained_(pending_real_buffers, *audio_source);
      }
    }
    // A stop drops what is still buffered or queued for DMA; running writes finish first so all of it is counted
    for (uint32_t waited_ms = 0; !this->write_gate_.close_when_no_writer() && waited_ms < WRITER_FINISH_WAIT_MS;
         waited_ms++)
      vTaskDelay(pdMS_TO_TICKS(1));
    this->credit_unplayed_(unrecorded_frames +
                           this->current_stream_info_.bytes_to_frames(audio_source->buffered_bytes()));
  }

  this->write_gate_.close();
  xEventGroupClearBits(this->event_group_, SpeakerEventGroupBits::TASK_IDLE);
  xEventGroupSetBits(this->event_group_, SpeakerEventGroupBits::TASK_STOPPING);

  audio_source.reset();

  if (staging_buffer != nullptr) {
    staging_allocator.deallocate(staging_buffer, dma_buffer_bytes);
    staging_buffer = nullptr;
  }

  xEventGroupSetBits(this->event_group_, SpeakerEventGroupBits::TASK_STOPPED);

  while (true) {
    // Continuously delay until the loop method deletes the task
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

esp_err_t I2SAudioSpeaker::start_i2s_driver(audio::AudioStreamInfo &audio_stream_info) {
  if ((this->i2s_role_ & I2S_ROLE_SLAVE) && (this->sample_rate_ != audio_stream_info.get_sample_rate())) {  // NOLINT
    // Can't reconfigure I2S bus, so the sample rate must match the configured value
    ESP_LOGE(TAG, "Incompatible stream settings");
    return ESP_ERR_NOT_SUPPORTED;
  }

  // Compute the output width so the driver, DMA buffers, and the task's conversion all agree. A stream wider than
  // the configured slot is narrowed to it, and a narrower stream keeps its width for the peripheral to pad into the
  // slot. The original ESP32 cannot clock a slot wider than its data, so there every stream is converted to the
  // slot's memory width instead.
  uint8_t output_bits_per_sample = audio_stream_info.get_bits_per_sample();
  if (this->slot_bit_width_ != I2S_SLOT_BIT_WIDTH_AUTO) {
#ifdef USE_ESP32_VARIANT_ESP32
    output_bits_per_sample = this->slot_memory_bits_();
#else
    const uint8_t configured_bits = static_cast<uint8_t>(this->slot_bit_width_);
    if (output_bits_per_sample > configured_bits) {
      output_bits_per_sample = configured_bits;
    }
#endif
  }
  this->output_stream_info_ = audio::AudioStreamInfo(output_bits_per_sample, audio_stream_info.get_channels(),
                                                     audio_stream_info.get_sample_rate());

#ifdef USE_ESP32_VARIANT_ESP32
  // Only a slot left at AUTO can reach this; every configured slot is converted to 16- or 32-bit samples above
  if (output_bits_per_sample % 16 != 0) {
    ESP_LOGE(TAG, "ESP32 supports only 16- or 32-bit output, got %u-bit", (unsigned) output_bits_per_sample);
    return ESP_ERR_NOT_SUPPORTED;
  }
#endif  // USE_ESP32_VARIANT_ESP32

#ifdef USE_I2S_AUDIO_FULL_DUPLEX
  if (this->parent_->is_full_duplex()) {
    // The parent set up the channel once from the configured format, so the stream must produce exactly that
    const audio::AudioStreamInfo required = this->full_duplex_stream_info_();
    if (this->output_stream_info_ != required) {
      ESP_LOGE(TAG, "Full duplex requires %u-bit, %u channel audio at %" PRIu32 " Hz",
               (unsigned) required.get_bits_per_sample(), (unsigned) required.get_channels(),
               required.get_sample_rate());
      if (this->output_stream_info_.get_channels() != required.get_channels()) {
        ESP_LOGE(TAG, "A resampler does not change the channel count; add a mixer speaker with num_channels: %u",
                 (unsigned) required.get_channels());
      }
      return ESP_ERR_NOT_SUPPORTED;
    }
    this->current_stream_info_ = audio_stream_info;
    // The speaker task will enable the channel after preloading.
    return this->acquire_full_duplex_channel_(I2S_EVENT_QUEUE_COUNT);
  }
#endif  // USE_I2S_AUDIO_FULL_DUPLEX

  if (!this->parent_->try_lock()) {
    ESP_LOGE(TAG, "Parent bus is busy");
    return ESP_ERR_INVALID_STATE;
  }

  // Reuse a kept channel while the stream format matches
  if (this->tx_handle_ != nullptr) {
    if (this->current_stream_info_ == audio_stream_info) {
      return ESP_OK;
    }
    this->delete_channel_();
  }

  this->current_stream_info_ = audio_stream_info;

  i2s_chan_config_t chan_cfg;
  i2s_std_config_t std_cfg;
  this->build_i2s_config_(this->output_stream_info_, chan_cfg, std_cfg);

  // The speaker task will enable the channel after preloading.
  return this->init_i2s_channel_(chan_cfg, std_cfg, I2S_EVENT_QUEUE_COUNT);
}

#ifdef USE_I2S_AUDIO_FULL_DUPLEX
audio::AudioStreamInfo I2SAudioSpeaker::full_duplex_stream_info_() const {
  return audio::AudioStreamInfo(this->slot_memory_bits_(), this->slot_mode_ == I2S_SLOT_MODE_STEREO ? 2 : 1,
                                this->sample_rate_);
}

void I2SAudioSpeaker::build_full_duplex_config(i2s_chan_config_t &chan_cfg, i2s_std_config_t &std_cfg) {
  this->build_i2s_config_(this->full_duplex_stream_info_(), chan_cfg, std_cfg);
#ifdef USE_ESP32_VARIANT_ESP32
  // The microphone shares this frame count. Its 16-bit mono buffers must be whole 32-bit words, so that each one holds
  // whole pairs for the sample swap.
  chan_cfg.dma_frame_num &= ~1U;
#endif
}
#endif  // USE_I2S_AUDIO_FULL_DUPLEX

void I2SAudioSpeaker::build_i2s_config_(const audio::AudioStreamInfo &output_stream_info, i2s_chan_config_t &chan_cfg,
                                        i2s_std_config_t &std_cfg) const {
  // The DMA buffers hold output-format (post-narrowing) samples, so size them from the output stream info.
  uint32_t dma_buffer_length = dma_buffer_frames(output_stream_info, dma_frame_multiple(output_stream_info));

  // Log DMA configuration for debugging
  ESP_LOGV(TAG, "I2S DMA config: %zu buffers x %lu frames", (size_t) DMA_BUFFERS_COUNT,
           (unsigned long) dma_buffer_length);

  chan_cfg = {
      .id = this->parent_->get_port(),
      .role = this->i2s_role_,
      .dma_desc_num = DMA_BUFFERS_COUNT,
      .dma_frame_num = dma_buffer_length,
      .auto_clear = true,
      .intr_priority = 3,
  };

  // Build standard I2S clock/slot/gpio configuration
  i2s_std_clk_config_t clk_cfg = {
      .sample_rate_hz = output_stream_info.get_sample_rate(),
      .clk_src = this->get_clock_source_(),
      .mclk_multiple = this->mclk_multiple_,
  };

  i2s_slot_mode_t slot_mode = this->slot_mode_;
  i2s_std_slot_mask_t slot_mask = this->std_slot_mask_;
  if (output_stream_info.get_channels() == 1) {
    slot_mode = I2S_SLOT_MODE_MONO;
  } else if (output_stream_info.get_channels() == 2) {
    slot_mode = I2S_SLOT_MODE_STEREO;
    slot_mask = I2S_STD_SLOT_BOTH;
  }

  // Configure the data bit width from the output (post-conversion) format, which is what is clocked out.
  i2s_data_bit_width_t data_bit_width = (i2s_data_bit_width_t) output_stream_info.get_bits_per_sample();
#ifdef USE_ESP32_VARIANT_ESP32
  // The original ESP32 clocks data at the slot width; a 24-bit slot sends the top 24 bits of each 32-bit sample
  if (this->slot_bit_width_ != I2S_SLOT_BIT_WIDTH_AUTO) {
    data_bit_width = (i2s_data_bit_width_t) this->slot_bit_width_;
  }
#endif
  i2s_std_slot_config_t slot_cfg;
  switch (this->i2s_comm_fmt_) {
    case I2SCommFmt::PCM:
      slot_cfg = I2S_STD_PCM_SLOT_DEFAULT_CONFIG(data_bit_width, slot_mode);
      break;
    case I2SCommFmt::MSB:
      slot_cfg = I2S_STD_MSB_SLOT_DEFAULT_CONFIG(data_bit_width, slot_mode);
      break;
    default:
      slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(data_bit_width, slot_mode);
      break;
  }

  slot_cfg.slot_bit_width = this->slot_bit_width_;
  if (this->slot_bit_width_ != I2S_SLOT_BIT_WIDTH_AUTO) {
    slot_cfg.ws_width = static_cast<uint32_t>(this->slot_bit_width_);
  }
  slot_cfg.slot_mask = slot_mask;

  i2s_std_gpio_config_t gpio_cfg = this->parent_->get_pin_config();
  gpio_cfg.dout = this->dout_pin_;

  std_cfg = {
      .clk_cfg = clk_cfg,
      .slot_cfg = slot_cfg,
      .gpio_cfg = gpio_cfg,
  };
}

uint8_t I2SAudioSpeaker::slot_memory_bits_() const {
#ifdef USE_ESP32_VARIANT_ESP32
  // The original ESP32 stores a 24-bit slot's samples in 32-bit words
  if (this->slot_bit_width_ == I2S_SLOT_BIT_WIDTH_24BIT) {
    return 32;
  }
#endif
  return static_cast<uint8_t>(this->slot_bit_width_);
}

}  // namespace esphome::i2s_audio

#endif  // USE_ESP32
