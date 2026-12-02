# LP UART and HP UART internal loopback (#22775)

`scripts/uart_lp/` (`lpt.hpp`, `sweep.hpp`, `retest.hpp`, per-chip configs, `run.sh`) needs no wires:
after every settings load `lpt::loopback()` sets `uart_ll_set_loop_back(UART_LL_GET_HW(port), true)`, waits 5 ms
and flushes (switching RX to the loop can clock in one glitch 0xFF byte). An `interval: 3s` lambda calls
`lpt::step(id(lp), id(hp))` (or `lpt::sweep(id(lp))`, `lpt::retest(id(lp))`), one step per call; the results are
`STATE`, `PAT`, `TIME`, `LTHR`, `RAW`, `LIVE`, `REBAUD` and `DONE` lines on the logger (the sweep logs `SW` and
`SWEEP DONE`, the retest `RETEST DONE`, both `DIV`). `TIME` measures the real bit rate from the first
write to `uart_wait_tx_done()` with esp_timer (good to about 0.01 %; PASS needs it within 2 %).
`run.sh NAME YAML SECONDS` builds, flashes and captures from a reset.

- Configs: `lpc6.yaml` (ESP32-C6 at 115200), `lpc6t.yaml` (19200 with an `rx_full_threshold` above the LP limit),
  `lpc6s.yaml` (baud sweep), `lpc6r.yaml` and `lpp4r.yaml` (retest), `lpp4.yaml` (ESP32-P4), `lps31.yaml`
  (ESP32-S31).
- The LP UART port number is SOC_UART_HP_NUM (C6: 2, P4: 5, S31: 4), so the `uart:` list needs that many HP entries
  first (a hardware logger UART counts). Its pins are fixed: C6 TX 5 / RX 4, P4 TX 14 / RX 15 (SDIO D0/D1 to the C6
  on the ESP32-P4 boards with a C6 co-processor; harmless while idle), S31 TX 6 / RX 7 (Ethernet MDIO and PHY reset
  on the core board; harmless without the ethernet component).
- Field names (IDF 6.1.1): `uart_ll_set_loop_back`, `lp_uart_ll_get_sclk`, threshold `conf1.rxfifo_full_thrhd >>
  UART_LL_REG_FIELD_BIT_SHIFT(hw)` (the LP fields are shifted by 3).
- Facts found: dev failed the LP setup with `uart_param_config(1169): rx flow thresh error`. The LP UART on XTAL_D2
  (20 MHz) cannot run divider integer 4095 with a non-zero fraction (4883 baud gave 26 kbaud on the wire) although
  IDF accepts it; 4095 + 0 (4884 baud) works. RC_FAST calibrates to about 15.86 MHz on the C6, 16.5 MHz on the P4
  and 17.9 MHz on the S31 (the S31 has a prescaler, so 2400 baud works). HP `set_rx_full_threshold(200)` (more than
  the 128 byte FIFO) lost about half of each 256 byte burst on dev.
- In loopback, LP thresholds of 15, 16 and 20 lost nothing, so loopback cannot show the LP over-FIFO loss.
- The retest steps 4882, 4883 and 4884 baud, sweeps, changes the baud at run time across 4883 and reads the divider
  back from `clkdiv_sync.val` (integer = bits 0 to 11, fraction = bits 20 to 23; the field is `clkdiv` on the P4 and
  `clkdiv_int` on the C6).
