# hdmi_cec

## HDMI-CEC two-board wire (#9189)

Two boards on one wire: promiscuous mode, a 0x8F request answered with 0x90 0x00, a `destination:`
filter on the reply handler, template buttons for each target plus lambdas calling
`send(source, dest, span)` as another initiator. Healthy numbers: device-side turnaround 15 to 22 ms,
round trip 144 to 156 ms. Press buttons over the API; judge timings from device logs (ESP32 light sleep
lags the press).

## SLWF-08 single node against a monitor (esphome#23316)

Kit: `scripts/hdmi_cec_slwf08/`. `common.yaml` is the SMLIGHT SLWF-08 base (ESP8266 ESP-12, CEC on GPIO14, which is
HDMI pin 13) with an API `send_frame(source, destination, int[] data)` action, "Poll all" (one header-only poll per
500 ms to addresses 0 to 14, as the send queue holds 4), "Ask TV" and a "Soak" switch that sends one frame every 3 s.
`example.yaml` adds `hdmi_cec:` with `send_as` buttons and "Wake TV". `drive.py HOST press:Name switch:Soak:on
'frame:8:0:8F' sleep:S` drives it; quote a frame step whose data has spaces.

- Board: no auto-reset (hold FLH while plugging USB, esptool `--before no-reset` at 115200), and it is also powered
  from the HDMI +5 V, so a USB power cycle alone leaves it in the flasher stub: unplug USB and HDMI, then replug. Logs
  on UART0 at 115200 over its CH340; after the first USB flash use OTA. No UART TX reaches the CEC line, so the
  `uart_id` transmit path cannot be tested on it.
- Own frames are never delivered to `on_message`, but the transmit tally proves the wire: "Send frame success" or
  "not acknowledged" means the node read back every byte it drove; "incorrect ... saw N bytes" means it did not.
  Broadcasts succeed with nobody listening; directed frames go unacknowledged 8 times and are dropped. An unwired
  ESP32 CEC pin reads back only the header ("saw 1 bytes"), and polls "succeed".
- A monitor without CEC answers nothing: no address acknowledges a poll and no frame arrives in promiscuous mode. The
  built-in replies need a second initiator: a CEC TV, or a second bench node on the same wire (HDMI breakout, pin 13
  to a bench GPIO, pin 17 to GND) with the two-board flow above.
- ESP8266 bit-banged transmit holds the loop for the whole frame ("took a long time (131 ms)" for a 5-byte frame);
  the UART transmit path addresses that, with a UART TX diode-coupled to the line.

## SLWF-08 against a real CEC TV (esphome#23316)

`example-tv.yaml` adds `tv-cases.yaml` (send and send_as with constant, empty, lambda, 15-byte and broadcast data,
plus queries 0x8F, 0x9F, 0x46, 0x8C and 0x83) and `inject-cases.yaml`. Never send a household TV Standby (0x36),
Active Source (0x82), key presses (0x44) or routing changes. A TV is logical address 0 and asks the node for 0x83, 0x46
and 0x8C every few seconds; the node's own address must not be 0 (4 works). Capture the board's serial log rather than
API logs, which drop lines while the bit-banged transmit holds the loop.

- `inject.hpp` reaches the protected `handle_received_message_` through an explicit instantiation member pointer, so
  `inject-cases.yaml` feeds received frames (queries, unknown opcode, Feature Abort, broadcast, from 0xF) without a
  second node, and times "Sending:" after a press from a sleeping loop.
- `fsum.py LOG` lists TX and RX frames, ACK outcomes, the Feature Aborts sent, latency and crash markers.
- UART path: add `uart-tx.yaml` (`debug: direction: TX` logs the encoder output); `uartstream.py LOG...` parses the
  whole TX stream as repeats of the reference encoding (`uartenc.py`) of each logged frame. Debug groups retries into
  odd lines, so compare the stream, not lines. On an ESP32-PICO-D4, GPIO16/17 are the in-package flash: a UART
  `tx_pin` there boot loops with "flash read err, 1000"; use GPIO25.
