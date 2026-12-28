# Simulated chips on the bus, fake Home Assistant, static buffers

`scripts/sim_buses/` and `scripts/static_buffer/`. Each header is added with `esphome: includes:` and wired in an
`on_boot` lambda, so no chip is needed. The wrappers take the real bus or SPI delegate and pass through every
address they do not simulate.

- `lcdsim.hpp`: `LcdSimBus`, an `i2c::I2CBus` wrapper that plays PCF8574 backpacks (P0 RS, P2 EN, P4 to P7 D4 to D7)
  driving HD44780 controllers. It decodes the EN-strobed nibbles and rebuilds the rows written after each 0x80 and
  0xC0 address command. `add()` up to three addresses, hand it to each `lcd_pcf8574` with `set_i2c_bus()` at
  `on_boot` priority 800, and call `report()` from an interval. `lcd_an.py SERIAL` checks the rows against the
  patterns its docstring lists (0x27 20x4, 0x26 16x2, 0x25 64x4), and fails on a display whose frame count does not
  grow between its first and last report, on a segment longer than its rows or on
  data past the 128 byte segment buffer, which the report counts as `overflow`, on a report from an address it does
  not expect, or on any read (`reads`; the driver never reads, so the simulator NACKs them). A 64x4 display hangs the
  code before #22331 in
  setup.
- HT16K33: use `templates/i2c_fake/htfake.hpp` with its test runner (see [fake_i2c.md](fake_i2c.md)).
- `mxsim.hpp`: `MxSniff`, an `spi::SPIDelegate` in front of the real one that keeps what each MAX7219 in a chain
  latches. Swap it in at `on_boot` priority 399 through `DelegatePeek::of(id(x))`:
  `auto &d = DelegatePeek::of(id(x)); d = new MxSniff(d, chips);`. `mx_an.py SERIAL CHAIN...`
  summarizes the reports, CHAIN being each name passed to `report()`, and fails on a named chain with no report line,
  on malformed transactions (byte count not two per chip, or a partial byte from `write()` or
  `write_cmd_addr_data()`, which are recorded and forwarded too), on a named chain with fewer than two report lines,
  or a chain whose transaction count stays 0 or stops growing, and prints PASS otherwise.
- `spysim.hpp`: the same delegate trick (both headers carry `DelegatePeek`, so one config can include both), logging length and FNV-1a hash of every transaction over 1000 bytes (whole
  frames, used for `pixoo`). `write()` and `write_cmd_addr_data()` are hashed and forwarded like `write_array()`;
  a partial byte or a bus width other than 1 is hashed as whole bytes, so the SPY line carries `odd`, the count of
  such transactions, and a dev vs PR hash match only holds when `odd` is 0 on both.
- `pisim.hpp`: drives two `packet_interface` stacks on cross-wired UARTs through `top()`, with payloads whose bytes
  are a function of their index so every byte is checked, and the index and length each side sent (last 256) so a
  truncated or split packet, or one whose slot a later index reused, counts as `rx_bad`. Send indices 0, 1, 2 and so
  on from each side: a skipped index counts as `rx_lost` and an old or repeated one as `rx_bad`. `report(tag, true)` once both links are idle ends each
  line in PASS only when that side received every packet the peer sent intact and the peer had no send refused;
  `missing` is the rest, packets still in flight or lost at the tail. `packet_transport` drops packets carrying its own device
  name, so a one-board test must use the layers directly.
- `hcsim.hpp`: a software SN74HC165 chain on ESP-IDF (data GPIO6, clock GPIO7, load GPIO10). A falling load edge
  latches the pattern and each rising clock edge drives the next bit onto the data pad, which is in
  `GPIO_MODE_INPUT_OUTPUT` so the component reads it from the same pin. Call `hcsim::report(label, loads0, clocks0)`
  after each window with `hcsim::loads` and `hcsim::clocks` from its start; it logs `INVALID` instead of a result
  when the GPIO or interrupt setup failed or the window saw no load or no clock edge, so a dead simulator cannot pass
  as a wrong but steady pattern.
- `ledprobe.hpp`: samples a status LED (or any output) pin every 2 ms from an `esp_timer`, off the loop task, and
  prints blink count, on time, period and the longest gap per window. It measures `status_led` while the loop is
  blocked (#16407). Pass `ledprobe::n` from the window start as the mark; a window with more than 400 edges logs
  `INVALID` and no result line instead of passing for a stalled LED. So does every window when the pin or timer
  setup failed or the timer has not sampled for 100 ms, so a dead probe cannot read as a quiet LED.
- `fakeha.py HOST OUT_PREFIX`: an aioesphomeapi client standing in for Home Assistant for `homeassistant` select
  mirrors. It answers state subscriptions from a table, pushes option and state changes (full, overfull, quoted,
  unparseable), checks each step through a "Dump" button, captures the action calls, churns 600 option updates
  while watching the heap, and checks the entity options after a reconnect. A step fails when either DUMP line is
  missing, and a rejected update also needs the device's rejection log line, so an update that never arrived cannot
  pass. Exits 1 on a failed step and prints PASS otherwise.
- `wizard_drive.py HOST`: finishes the device wizard through aioesphomeapi 46.28 (`device_wizard`,
  `wizard_input_set`), answers the subscriptions the inputs create and checks the values reached the entities.

## Static buffers (`cg.static_buffer`)

`scripts/static_buffer/` holds two local external components and `static-buffer-dut.yaml`, which loads them:
- `sbtest` allocates three buffers with `cg.static_buffer` (37 `uint8_t`, 5 `uint32_t`, and `const char *` sized by
  a C++ expression) and checks at setup that they are zeroed and aligned, then fills each completely; at
  `dump_config()` it checks no other instance's fill reached them. Two instances prove the buffers are distinct.
  Both `SBTEST` lines end in `PASS` or `FAIL`; the `dump_config()` one passes only when the setup checks passed too.
- `sbpsram` asks for `psram=True` and uses the pointer codegen hands it: the static buffer without PSRAM, or a
  zeroed `psram_buffer<T>()` with a `psram:` block, which logs `external=1` (nullptr if the allocation failed).
  It also gets a plain 8 word `uint32_t` static buffer, which must be non-null, aligned and zeroed at start and read
  back its fill (`plain=1`). Its `dump_config()` line ends in `PASS` only when both readbacks match, both buffers
  were zeroed at start and, with PSRAM, the PSRAM one is in external RAM.

## Gotchas

- Some "classic" devkits with a CP2102N carry an ESP32-PICO-D4. GPIO16 and GPIO17 are its flash pins, and an
  ESP-IDF build that drives them hits the interrupt watchdog. Use `board: pico32` and GPIO9/GPIO10.
- An `addressable_light` display writes nothing until its light is turned on.
- Before calling a rebased PR's change trivial, diff the PR's own diff (head against its parent) old against new: a
  move that looks like a merge only can carry real commits from below.

## TRF7962A fake chip (#22188)

`scripts/trf7962a_sim/`: `trfsim.hpp` replaces the SPI component's bus (`SPIComponent` is final, so `spi_bus_` is
reached through the explicit-instantiation member pointer trick) with a `FakeBus` from `on_boot` priority 800, between
the bus (1000) and the reader's setup (600). The bus hands both of the reader's clients (MODE0 write, MODE1 read)
delegates on one register, FIFO and IRQ model; the IRQ pad is switched to input/output after setup and driven by the
model. `trfpr.yaml` runs the tag scenarios (none, present, slow, flaky, swap, collision, CRC, error flag, bad MSB,
TX only, stuck IRQ) and prints per-phase counters (CS, field timing, TX payload, reads without an address). The
same FakeBus approach works for any SPI chip whose reply depends on the address byte inside one CS window, which the
ESP32 SPI slave cannot fake.
The header targets the SPI API of the #22188 branch (`SPIBus` and `SPIComponent::spi_bus_`); dev has since dropped
`SPIBus`, so on a newer tree the bus hook has to move to the new delegate creation before it builds.

## ATM90E32 fake chip (#23472)

`scripts/atm90e32_sim/`: `atmsim.hpp` is a fake ATM90E32 (1024 x 16-bit registers; mode 3 frames of a 16-bit address
word with bit 15 = read, then 16 data bits; LastSPIData 0x78 follows every other read and every write) with per
register read and write counts, a transaction count and a bad frame length count. The hook is the one the SX127x kit
uses: an `interface: software` bus whose CLK, MOSI and MISO, and one fake `CsPin` per hub, are swapped in at on_boot
**1001**, before the bus sets up at 1000, so the real pads are never driven (`atm66.yaml` also sets
`early_pin_init: false`).
- `atmrun.hpp` runs three hubs on the shared model (hub0 without status text sensors, hub1 with frequency_status
  only, hub2 with phase_status a/b/c and frequency_status, all `update_interval: never`). Per scenario it loads
  EMMState0/1 and IRMS B, calls one hub's `update()`, and on the next 100 ms tick logs `COUNT` (transactions, EMMState
  reads, an `addr:reads/writes` list), `MALLOC` (malloc calls in that cycle through `-Wl,--wrap=malloc`), `TS` and
  `TSHEX` (text sensor states and their bytes, after hub2's cycles) and `SN` (every sensor, in scenarios 0, 7 and
  the last). `ALLDONE` ends the run.
- `atm-common.yaml` is the package; `atm32.yaml` (ESP32-S3, log on USB Serial/JTAG) and `atm66.yaml` (ESP8266) set
  the platform and pads. One 45 s `serial_capture.py --reset` capture per build covers it. Compare PR and dev with
  the line numbers stripped (`sed 's/\[atm90e32:[0-9]*\]/[atm90e32]/'`). `sz32.yaml` and `sz66.yaml` with
  `size-common.yaml` are plain configs for flash and RAM deltas.
- ESP8266: lx106 has no `__atomic_fetch_add_4`, so `atmrun.hpp` uses volatile counters there, and the logger needs
  `tx_buffer_size: 1024` so the hub2 COUNT line is not cut. ESP8266 MALLOC counts are noise (1 to 3 per cycle even on
  hub0, and they differ between two runs of one image); ESP32 MALLOC counts are stable.
- On #23472 the PR read EMMState0/1 0/0 times per update with no status sensors, 0/1 with frequency status only and
  1/1 with phase and frequency status (dev 1/2 always); text sensor states, warnings and every sensor value matched
  dev.

## SX127x fake chip (#22733)

Real SX1276 and SX1262 boards, their pins and the RF safety rule are in `reference/boards.md`
(LoRa boards with real 915 MHz radios); use them for receive-only checks such as the noise floor.

`scripts/sx127x_sim/`: `sxsim.hpp` is a fake SX1276, `sxrun.hpp` the scenario runner, `sxsim.yaml` the ESP32-PICO-D4
config (no Wi-Fi; `sxpr.yaml` and `sxbase.yaml` are two-line wrappers setting `substitutions: flags: -DSXSIM_PR` or
`-DSXSIM_BASE` and `packages: sim: !include sxsim.yaml`, since `-s flags -D...` is parsed as an option).
- Hook, no private access needed on the current SPI API (`SPIBus` is gone; `register_device()` builds the delegate in
  the client's `spi_setup()`): the bus is `interface: software`, and at on_boot 800 `set_clk/set_mosi/set_miso` on the
  bus and `set_cs_pin` on the radio swap in fake `GPIOPin`s, so the real `SPIDelegateBitBash` clocks every bit into
  the model (the MISO read drives the bit engine, as the PR's own gtest helper does). Works on any driver revision.
  The fake pins live in `spibits.hpp` (`PinSet` bound to a `SpiChip` with per byte reply and receive hooks, a lock
  hook and an `after_end()` that runs outside the lock), shared by `sxsim.hpp`, `sxair.hpp` and `sxrec.hpp` and
  buildable on the host; ESPHome copies only the files in `includes:`, so every config lists it.
  `InternalGPIOPin` is a final platform class alias, so rst and DIO0 cannot be faked on old drivers; rst is a real
  pad and a RegVersion read resets the model instead. DIO0 is GPIO4 with pulldown, switched to INPUT_OUTPUT at on_boot
  399 and driven by the model, so the rising edge interrupt really fires.
- Send completion runs from a one-shot `esp_timer` (`M.tx_ms`), because a blocking `transmit_packet()` spins on the
  DIO0 pad with no SPI traffic and no loop; model state is shared under a `portMUX`.
- Faults: `M.fail_mode_writes = N` (RegOpMode writes ignored, mode reads back old), `M.tx_never`,
  `sxsim::arm_rx_on_standby({...})` (a packet completes just as a send writes standby), `M.version`, CRC error inject.
  The chip ignores mode requests other than standby/sleep while a send is still going out (counter `ign_tx`).
- The FSK FIFO is one 64 byte queue for TX and RX, cleared on sleep and on entering RX, so a send that writes over a
  waiting FSK packet transmits the received bytes (dev did that in #22733's test). LoRa TX leaves the chip in standby
  with TX_DONE set; FSK stays in TX with PacketSent.
- `sxrun.hpp` boot cases use `RTC_NOINIT` plus `esp_reset_reason() == ESP_RST_SW` (a flash or EN reset starts at case
  0): 0 LoRa and FSK sequence (traces of one blocking send per modulation as `TRACE` lines, receive, rx before send, raw
  set_mode_tx, async OK/BUSY/INVALID/timeout/cancel, actions during a send, runtime mode failure with a 6 s watch),
  1 blocking send that never completes, 2 wrong version, 3 mode failure at setup, 4 `ALLDONE`. One 75 s capture with
  `--reset` covers all of it. `STATE` lines print the model counters.
- On #22733, dev lost a packet waiting at send start (LoRa) or sent it as its own (FSK), delivered a stale packet after
  raw TX mode (LoRa) or two empty ones (FSK), and was marked failed after a blocking send timed out because RX is
  refused while the chip is still in TX. The PR passed every case.

## SX127x long packets: FIFO level model (#18547)

`scripts/sx127x_sim/sxair.hpp` models FSK long packet receive: `sxair::stream(&model, data, len, cut)` puts one packet
on air towards that receiver only and feeds it into the 64 byte FIFO byte by byte at the bitrate in its RegBitrate,
after the preamble and sync word airtime (a 100 us `esp_timer`, started by `add_streamer(&model, dio1_gpio)`).
RegIrqFlags2 has FifoFull, FifoEmpty, FifoLevel (count > RegFifoThresh & 0x3F) and FifoOverrun; a byte that lands on a
full FIFO is lost and sets FifoOverrun (counter `overruns`), and writing FifoOverrun clears it and the FIFO, which
otherwise survives RX re-entry in the unlimited length format. A fixed length FSK packet whose length differs from
RegPayloadLength is dropped (`rx_too_long`). DIO1 follows RegDioMapping1 bits 5:4 (00 FifoLevel, 01 FifoEmpty,
10 FifoFull) on a second real pad (`Radio::dio1_gpio`, switched by `late_pins()`). Leaving RX mid packet loses the
rest (`stream_lost_sync`). `noise_after` keeps feeding
random bytes after the packet (or the cut) while the receiver stays in RX, as an unlimited length receiver probably
does on a real chip (not verified). RegRssiValue (0x11) returns the packet level while one is heard or held, else a
-115 dBm floor. Register bursts auto-increment (the FIFO address stays fixed). `sxair::deliver()` hands a short packet
over at once (PayloadReady or RxDone) for the short and LoRa cases. The air holds up to 8 radios.
- Runner: `lprun.hpp` with `gen_lp.py NAME pr|q|dev [pico|s3box]`, run in this folder with a NAME starting with `lp`.
  Six radios (FSK variable, FSK fixed 32, LoRa, fixed 200 long, one-byte length lambda, 0xA5 plus 16-bit length lambda
  with -1 on 0xFF), each on its own software SPI bus with fake pins; `q` swaps in one 100 byte long radio (the shared
  buffer must stay at 255), `dev` keeps only the three short radios. Cases: short regressions, bitrate sweep 4.8 k to
  300 kbps, a loop blocked 5 to 20 ms every 20 ms, lambda lengths 10/100/256/300/1024/1100, marker drop, stalls (cut
  mid air), runtime `set_payload_length(2000)`, and a 10 min soak with heap and loop task allocation counts
  (`CONFIG_HEAP_USE_HOOKS`). `lp_run.sh NAME PORT SECS` flashes the factory image and captures from a reset;
  then runs `lp_an.py run-NAME.txt`: one row per case with its driver warnings, exit 1 on a reboot, a case with no
  result, no `LP ALLDONE`, a bitrate mismatch, `LP CFGBAD`, `LP TIMEOUT`, soak allocations or no `LP SOAK`,
  `LP NOHOOK`, bad, missing, extra or stray packets, an underflow, or an overrun (block15/block20 may overrun and
  miss packets). A PR run takes about 13 min.
- Pads: on an ESP32-PICO-D4 the interrupt lines are GPIO4/22/21/19/23/18; on an ESP32-S3-BOX-3 the dock PMOD pins
  GPIO9 to 14. Keep them clear of anything else wired to the board.
- Limits: the fake SPI is bit banged at the speed of the model, so the drain rate is not a real SPI bus, and nothing
  else runs (no Wi-Fi). The overrun edge in the block cases matches the arithmetic (64 bytes at 38.4 kbps = 13.3 ms).
- On #18547 every byte arrived right from 4.8 k to 300 kbps (FIFO peak 34 of 64 at 300 k), an overrun happened only
  when the loop was blocked 15 ms or more at 38.4 kbps and the radio recovered after it, and 6690 packets in 10 min
  made no allocation with a flat heap.

## Two radios and a simulated air (#21110)

`scripts/sx127x_sim/sxair.hpp` (models and air), `sxlink.hpp` (runner), `gen_pair.py OUTDIR` (writes `lpair` two SX127x
LoRa, `fpair` two SX127x FSK, `xpair` SX127x plus SX126x LoRa, each with a `<name>_glue.h`, and copies the shared
headers next to them). One ESP32-PICO-D4
firmware, two software SPI buses; at on_boot 1100 (before the buses' setup at 1000) the bus pins, CS, reset and SX126x
busy are swapped for fake pins (needs the `GPIOPin *` reset setter from #22733), so the only pads used are the interrupt
lines GPIO4 (A) and GPIO22 (B), switched to input/output at on_boot 300. Shared real pin numbers need
`allow_other_uses`.
- SX126x fake: command parser on CS rise (SetPacketType, SetModulationParams, SetPacketParams, SetDioIrqParams,
  ClrIrqStatus, WriteBuffer, SetTx/SetRx/SetStandby/SetSleep), replies per byte position for ReadRegister (version
  string at 0x0320), ReadBuffer, GetIrqStatus, GetRxBufferStatus, GetPacketStatus; BUSY is a fake pin that is always
  low; IRQ bits latch only when in the IRQ mask, DIO1 = irq & dio1 mask.
- Air: airtime from the sender's own registers and commands (Semtech LoRa formula; FSK bytes at the bitrate), delivery
  to every receiver that stayed in RX, RSSI and SNR per receiver, collisions give a CRC error, knobs `AIR.drop_next`,
  `AIR.corrupt_next`, `jam(radio, ms or UINT32_MAX)`, `tx_never`. A receiver shows a signal while a packet is on air
  (SX127x LoRa ModemStat, FSK IrqFlags1 sync match held until read, SX126x preamble/sync/header IRQs).
- Gotcha: both radios share one main loop, so while one radio's blocking send runs the other cannot read its FIFO
  and the next packet overwrites the unread one (first runs lost 12 of 53 and no HDLC link came up). The model
  holds a packet that lands while the previous one is unread and hands it over from the 1 ms air tick once the
  driver has read the previous one and 3 ms passed with no SPI on that radio (draining at the flag clear corrupts
  the read in progress). A held packet must clear the receiver's signal, or listen before talk sees a phantom busy
  radio. Counters `held` say how often it happened; say in results that this is a simulator artifact.
- Raw links share the radios with the layered links, so a raw send can be refused by listen before talk while the
  layered links talk; retry. Raw test packets start with 0xEE and carry a length-derived pattern.
- `tx_over_signal` counts sends started while the sender showed a signal: 0 outside the hold cap phase means listen
  before talk never sent over a packet.
- The run ends with `DONE fails=N`: values that never arrived, refused sends of valid sizes, accepted oversize sends, a
  refused peer send in the listen before talk phase, held sends never released, no release in the hold cap phase and
  raw packets with a bad pattern or that did not arrive exactly once at their size. `AIR` lines also count FSK FIFO
  writes dropped when full and reads when empty (`fifo_over`, `fifo_under`).

## SX1231 / RFM69 fake chip (#23170, #23623)

`scripts/sx127x_sim/sxair.hpp` also has `Sx1231` (register model on the same air) and `Sx1231Rst` (the SX1231 reset is
active high); `install_sx1231()` swaps the fake pins in at on_boot 1100 like the SX127x and SX126x helpers. No real
SX1231 or RFM69 is needed.
- Model: a 66 byte FIFO shared by TX and RX (length byte first in variable length mode), mode bits 4:2 of RegOpMode with
  ModeReady at once, DIO0 per RegDioMapping1 bits 7:6 (TX 00 PacketSent; RX 01 PayloadReady, 00 CrcOk), IrqFlags1
  SyncAddressMatch while a packet is on air and until the FIFO is read (only in RX), IrqFlags2 FifoNotEmpty,
  PacketSent, PayloadReady and CrcOk, RegRssiValue = -2 x dBm at 0x24, version 0x24, writing FifoOverrun empties the
  FIFO, RestartRx clears the timeout flag. The chip drops a CRC error itself (no PayloadReady), a variable length
  packet longer than RegPayloadLength, and a packet whose length differs from a fixed payload length when CRC is on.
  Register bursts auto-increment (the FIFO address stays fixed).
- Knobs: `force_len_next` (the next delivered packet carries a length byte of 0 or 70, to reach the driver's invalid
  length drop), `timeout_flag` (RX timeout without sync; the driver's stall check writes RestartRx),
  `phantom_send()` (the model sends without the driver, so the other radio's listen before talk sees a busy channel).
  `log_sx1231()` prints the model counters.
- SPI record A/B: `sx1231_p623.yaml` (ESP32-PICO-D4, two simulated SX1231 on GPIO4 and GPIO22, logger at 460800,
  about 50 s per build) with `sx1231_sprec.hpp` (records MOSI and MISO per chip select window, folding repeats) and
  `sx1231_p623.hpp` (the runner). It records setup (from on_boot 1100), variable length 1..64 both ways,
  `set_payload_length(L)` plus `configure()` and fixed length L both ways for L 1..64, then back to variable length;
  on_packet checks bytes, length, RSSI (a half-dB value set per packet on the receiving model) and that SNR is NAN, and
  wrong-size fixed sends must be refused. `P6RESULT` sums it up. Capture one run per build with `serial_capture.py
  --reset --baud 460800` and compare with `sx1231_spcmp.py DEV.txt PR.txt`: it compares the streams without the 0x27/0x28 polls,
  whose number follows loop timing, and exits 1 on a difference, a run without `P6DONE` or a failed `P6RESULT` counter.
- On #23170 every size 1..64 went through byte for byte both ways, 65 was refused, and invalid length bytes 0 and 70
  were dropped with a warning.

## SX127x SPI byte stream A/B (#22776)

- Host: copy `scripts/sx127x_sim/sx127x_spi_record_test.cpp.example` as a `.cpp` into `tests/components/sx127x/` of
  each tree and run `SX127X_RECORD=<file> script/cpp_unit_test.py sx127x` (the env var reaches the test binary). It
  sweeps FSK and LoRa frequency, bitrate, deviation and preamble edges through setup, configure() and 1 byte and
  largest sends against a register file with burst auto-increment (FIFO address fixed), and writes CASE/T/REGS/FIFO
  records. Case labels must be unique (an index is prefixed) or the compare silently drops cases. `compare_spi.py BASE
  PR` checks register files and FIFO exactly and compares the transactions flattened into per-register operations, so
  only grouping may differ.
- Device: `sxrec.hpp` with `recsw.yaml` (software bus, fake pins at on_boot 1100) or `rechw.yaml` (ESP-IDF hardware bus
  `interface: spi2`), two short wrappers setting the substitutions of `rec.yaml`: a tee delegate robbed into `SPIClient::delegate_` at on_boot 800 sends every byte through the
  real SPIDelegateHw and feeds the model; the radio's own spi_setup() then logs "Device already registered" once and
  keeps the tee. SPI3 as a slave sniffer (CLK 18, MOSI 23, CS 5 routed in, nominal CS GPIO14 high) captures each chip
  select window up to 64 bytes and compares it with what the driver sent ("WIRE ok/differ" line). Records print as
  "REC ..." lines; compare_spi.py reads the two device logs directly (it cuts each line at "REC " and joins the
  "REC +" continuation lines) and fails a log whose WIRE line counts differing or uncaptured windows. The host
  harness keeps its own register file and pins, so the copy step stays one file.

## Generic SPI register chips (#23539)

`scripts/spi_rec/spirec.hpp` (README there) fakes the register chips of 20 SPI drivers on one bus and records every
chip select window, so a change to the SPI device helpers can be compared byte for byte between a PR and dev without
any of the chips. On a software bus the fake pins feed the models; with `-DSPIREC_HW` a tee delegate in front of the
real ESP-IDF hardware delegate feeds them and SPI3 as a slave sniffer records what really went over the wire (a tee
only on ESP-IDF targets without SPI3, ESP8266 and RP2040). On #23539 this showed that an ESP-IDF `read_array` clocks stale bytes out on MOSI where
a per-byte `transfer(0)` sends zeros.

## Serial NOR flash fake chip (#24205)

`scripts/sim_buses/nor_flash_sim/`: `norsim.hpp` is a GD25Q64/W25Q64-style chip written from the datasheets (not from
the PR's gtest fake), `norrun.hpp` and `norcases.hpp` the boot-case runner, `norsim.yaml` the ESP32-S3-BOX-3 config
(16 MB octal PSRAM, ESP-IDF, no Wi-Fi) and `norreplay.py LOG` the host-side replay of the raw writes, which exits 1
when a region CRC does not match, the log has no `ALLDONE` line, `ALLDONE` reports a crash or a failed check, the
log has a `RES ... FAIL` line, the `CASE <n> start` lines are not 0, 1, 2, ... in order (a second case 0 means a
reset restarted the run), or an `OP` line runs past the image or lacks its seed. It needs the `nor_flash` component,
which is not on `dev` until #24205 merges: build on that PR's tree (or add it with `external_components`).

- Hook: a software SPI bus whose CLK, MOSI and MISO and the driver's CS are swapped for fake pins at `on_boot`
  priority 1001 (before the bus at 1000; the driver is at 800); WP and HOLD are recording pins given through
  `set_wp_pin` and `set_hold_pin`. MISO is read once per bit and drives the bit engine; a frame runs on the CS rise
  (program, erase, WREN and B9 only at a byte boundary, erase only with exactly 4 bytes, WREN, WRDI and B9 only with
  exactly 1, program with at least one data byte; other lengths count as `bad_len`).
- Model: 9F, 03, 0B (one dummy byte), 06/04, 05, 02 (ANDs into the array, wraps in its 256 B page, `page_wrap`
  counter), 20 (4 KiB), B9/AB with tRES1 20 us (`too_early`), WEL needed and cleared (`wel_missing`), WIP from
  `esp_timer_get_time()` (page 0.7 ms, erase 45 ms; `time_scale_pct`, `override_page_us`/`override_erase_us`,
  `stuck_next`). While busy every command but 05 is ignored and counted (`busy_viol`; AB separately as
  `busy_viol_ab`); in deep power-down everything but AB is ignored (`dpd_ign`, MISO 0xFF). `status_bits` 0x1C is
  block protect (writes refused); `absent` with `fill` 0x00 or 0xFF is no chip. A write window (`set_window`)
  counts program and erase outside a partition (`oob`). A 32-entry command ring, a count of every B9 sent and the deep
  power-down flag live in RTC_NOINIT, so the next boot shows what the last shutdown sent (snapshot the ring at boot,
  before the driver's setup traffic wraps it; case 3 checks the B9 count, which cannot wrap).
- Storage: 8 MiB in `EXT_RAM_NOINIT_ATTR` PSRAM (`CONFIG_SPIRAM_ALLOW_NOINIT_SEG_EXTERNAL_MEMORY: y`,
  `CONFIG_SPIRAM_MEMTEST: n`), kept across a software restart. Two traps: octal PSRAM timing calibration rewrites the
  first bytes of PSRAM at every boot, so the array sits after a 64 KiB guard; and dirty PSRAM cache lines are lost at
  `esp_restart()`, so a shutdown handler calls `Cache_WriteBack_All()` (checked as
  `shutdown_handler_registered`). Without either, the first 64 KiB of the image changed across a reboot.
- Cases, one per software restart (`R.next_case` in RTC_NOINIT; a flash, EN, USB or power-on reset is case 0 with an
  erased chip, and any other reset that starts over logs `RES c0 unexpected_reset FAIL`):
  0 detection, raw chip and partition I/O (first, middle and last block, page and block crossing, unaligned, AND,
  out of range, a read over 4 KiB), littlefs files and region CRCs through the driver; 1 data kept over the reboot,
  3x slow, a 1.2 s erase, a 9 ms program, a 30 ms program (timeout, then recovery), then stuck for 10 s of normal
  loop with the file log writing; 2 erase stuck at shutdown (no B9 expected); 3 erase still running for 300 ms at
  boot; 4 block protect; 5 and 6 1 MiB and 512 KiB IDs (partitions that do not fit); 7 a 32 MiB ID (capped at
  16 MiB); 8 and 9 IDs 00 and FF; 10 littlefs soak (`NORRUN_SOAK_MS`, 15 min) with the file log; 11 verify after the
  reboot and `ALLDONE`. One `serial_capture.py --reset` capture of about 25 min covers it; judge with
  `grep "RES .* FAIL"` and `norreplay.py`.
- The bit-banged bus reads about 170 KiB/s, so a CRC of 7 MiB through the driver takes 43 s.
- On #24205 all 144 checks passed with no busy violations, the replay CRCs matched and the 15 min soak ran 7562
  clean operations.
