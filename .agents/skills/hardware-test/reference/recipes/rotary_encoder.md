# rotary_encoder

## Quadrature driven from output pins (#23372)

`scripts/rotary_encoder/`: the real encoder ISR fed by two output pins. `re_harness.hpp` runs 90 cases from a 400 ms
interval (resolution 1, 2 and 4 x 1, 5 and 50 cycles each way, partial forward and back, mid-cycle reversal, A
bounce, min/max clamp, 50 us and 0 us bursts) and logs `RE case=... value= cw= ccw=` per case, then an ESP8266
cycle-count ISR bench (`RE isrbench`), then a restore check across `App.safe_reboot()` (`RE restored value=`).

- `esp8266.yaml`: NodeMCU with jumpers GPIO12 -> GPIO14 (A) and GPIO13 -> GPIO4 (B); the boot line `RE jumper check`
  shows whether they are in place. `esp32c3.yaml`: no jumpers, GPIO3 and GPIO10 set to INPUT_OUTPUT drive themselves
  (`-DRE_DRV_A/B`); `logger: hardware_uart: UART0` on CP2102N boards.
- `run.sh NAME [SECONDS]` (env `TREE`, `PORT`, `YAML` to build another file as NAME) compiles, uploads and captures
  one run from a reset; compare `grep -ao "RE case=.*"` (no timestamps) of a PR and a dev capture line for line.
  The results are deterministic: dev, PR, ESP8266 and C3 matched byte for byte.
- Resolution 4 gives 4N-1 for a run whose direction differs from the previous run, on dev too: the decoder state
  carries over between cases, so keep the case order when diffing.
