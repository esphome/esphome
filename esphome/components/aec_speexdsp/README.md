# SpeexDSP acoustic echo cancellation

`aec_speexdsp` removes the device's own playback from one microphone. A four-slot
TDM ADC captures the microphone and an analog copy of the loudspeaker signal on
the same clock. The filter learns the path from speaker to microphone and
suppresses residual echo and background noise. It keeps adapting during playback
and when a microphone consumer stops.

## Hardware and signal path

Use an ESP32-P4 or ESP32-S3 with ESP-IDF, PSRAM and a dedicated `i2s_audio` bus.
The ESP32 drives Philips-format TDM with four 16-bit slots at 16 kHz.
The DAC receives the same mono sample in slots 0 and 1 and silence in slots 2
and 3. Both ESPHome audio streams use signed 16-bit mono PCM at 16 kHz.

Check the board schematic for an actual playback loopback to the ADC.
A second microphone cannot supply that reference. The reference must capture
playback before the sound reaches the microphone. Keep it below clipping,
including at the highest speaker volume you intend to use.

## Waveshare ESP32-P4-WIFI6-Touch-LCD-7B

This standalone example plays a short tone at boot. Check the board revision
before copying the pins and `engineering_sample` setting. On this design ES7210
inputs MIC1 and MIC2 appear in slots 0 and 2. MIC3 carries the amplifier
reference in slot 1. The gain list follows ADC input order.

```yaml
esphome:
  name: aec-demo
  on_boot:
    priority: -100
    then:
      - speaker.volume_set:
          id: voice_speaker
          volume: 50%
      - aec_speexdsp.play_wake_beep: voice_audio

esp32:
  board: esp32-p4
  engineering_sample: true
  flash_size: 32MB
  framework:
    type: esp-idf

logger:

psram:
  mode: hex
  speed: 200MHz
  ignore_not_found: false

i2c:
  sda: GPIO7
  scl: GPIO8
  frequency: 400kHz

audio_adc:
  - platform: es7210
    tdm: true
    channel_gains: [33dB, 33dB, 0dB, 0dB]

audio_dac:
  - platform: es8311
    id: speaker_dac

switch:
  - platform: gpio
    id: speaker_amp
    pin: GPIO53
    restore_mode: ALWAYS_ON

i2s_audio:
  id: audio_bus
  i2s_mclk_pin: GPIO13
  i2s_bclk_pin: GPIO12
  i2s_lrclk_pin: GPIO10

aec_speexdsp:
  id: voice_audio
  i2s_audio_id: audio_bus
  i2s_din_pin: GPIO11
  i2s_dout_pin: GPIO9
  microphone_slot: 0
  reference_slot: 1

microphone:
  - platform: aec_speexdsp
    id: voice_mic

speaker:
  - platform: aec_speexdsp
    id: voice_speaker
    audio_dac: speaker_dac
```

## Configuration

Configure one hub, one microphone and one speaker. The platforms select the
hub automatically or accept `aec_speexdsp_id: voice_audio`. Configure the ADC
and DAC separately for the same sample rate and bit depth. Leave the bus's
`full_duplex` option off. The hub allocates the paired TDM channels itself.

| Hub option | Meaning | Default |
| --- | --- | --- |
| `i2s_audio_id` | Dedicated bus with BCLK, LRCLK and MCLK if required by the codecs | Auto-selected |
| `i2s_din_pin` | Data from the ADC | Required |
| `i2s_dout_pin` | Data to the DAC | Required |
| `microphone_slot` | Microphone input, 0 to 3 | 0 |
| `reference_slot` | Playback input, 0 to 3, distinct from the microphone | Required |
| `filter_length` | Echo path in samples, powers of two from 256 to 4096 | 1024 (64 ms) |
| `noise_suppression_level_db` | Background noise attenuation, 0 to 60 dB | 15 |
| `echo_suppress_db` | Residual echo attenuation during playback, 0 to 60 dB | 40 |
| `echo_suppress_active_db` | Residual echo attenuation when speech is likely, 0 to 60 dB | 15 |
| `agc_max_gain_db` | Maximum automatic gain, 1 to 60 dB, or 0 to disable | 0 |
| `playback_gain_db` | Attenuation applied to both playback and the beep, −60 to 0 dB | −12 dB |

Use plain integers for the suppression and automatic gain settings. Larger
suppression values remove more sound. If your voice fades during playback,
reduce `echo_suppress_active_db` first. Optional automatic gain control targets
25% of full scale. It limits boost for the first 200 ms of playback and waits
for sustained microphone activity before boosting again. The gate only
controls gain. It never mutes the microphone or triggers an automation.

Each additional 256 samples of filter length covers 16 ms of echo and costs
6 KiB for the playback history and two sets of filter weights. The DSP prefers
internal RAM for the working state and filters up to 1024 samples. It falls
back to PSRAM when allocating a buffer would leave less than 96 KiB of
internal RAM free. Longer filters always store the history and
weights in PSRAM. The startup log reports the DSP buffer sizes for each
memory type.

## Wake confirmation

With networking and the native API configured, use the standard voice assistant.
Move the boot beep into the wake handler to acknowledge each detection.

```yaml
micro_wake_word:
  id: wake_detector
  microphone: voice_mic
  models:
    - model: okay_nabu
  on_wake_word_detected:
    - voice_assistant.start:
        wake_word: !lambda return wake_word;
    - aec_speexdsp.play_wake_beep: voice_audio

voice_assistant:
  microphone: voice_mic
  speaker: voice_speaker
  micro_wake_word: wake_detector
  wake_word_audio:
    buffer_duration: 1500ms
  on_client_connected:
    - micro_wake_word.start:
  on_end:
    - micro_wake_word.start:
```

Start the assistant before playing the cue so the automation does not delay
capture. This component does not keep a second pre-roll buffer. ESPHome's
`voice_assistant` can buffer `wake_word_audio` when Home Assistant requests
wake word verification. Omit the `wake_word_audio` section if you do not use
verification. Other sessions cannot rely on that audio being sent.

The action mixes a 100 ms, 1 kHz tone with 5 ms fades into playback.
It returns immediately so the assistant can start listening during the cue.
`speaker.stop` cancels queued audio and the tone. Audio already sent to the
DAC can still play. Lambdas can call `id(voice_audio).play_wake_beep()` and
`id(voice_audio).is_wake_beep_active()`.

## Checking audio

1. Start with the boot tone. If it is silent, check amplifier enable, DAC
   volume, clock pins and data direction.
2. Confirm speech works in a quiet room. If speech is faint, check the
   microphone slot and ADC gain before adding digital gain.
3. Play speech through the device for a few seconds so the filter can adapt.
   If strong echo remains, check the reference slot and reduce playback gain
   or ADC reference gain. Clipping prevents the filter learning the echo.
4. Increase the filter length for longer reflections. Shorten it if audio
   breaks up. Each 256-sample block must finish in 16 ms. If processing runs
   over budget, the task yields and logs a warning. Repeated overruns can
   drop audio. Shorten the filter if you see these warnings.
   A TDM read or write error stops the task. Check the logs and restart
   the device after fixing the bus or clock settings.

## Source and licensing

`speex_dsp.c` contains the floating-point mono subset of
[SpeexDSP](https://github.com/xiph/speexdsp) adapted from
[esphome-aec at 9aadd1b](https://github.com/matt123p/esphome-aec/tree/9aadd1ba6b41413db2602679c01361f61ae7b2ab/src/esphome/aec_speexdsp).
It uses ESP-DSP 1.8.2 for the FFT. The two processing stages share one
16-byte-aligned FFT workspace. The SpeexDSP copyright notices and BSD terms
are in the C source. The ESP32 adaptations carry the following license.

```text
MIT License

Copyright (c) 2026 matt123p

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
