# scheduler

## Scheduler and loop wake A/B (#20356)

An external component whose template button arms an SDK `os_timer` (50 ms, one shot) on the ESP8266;
the callback runs in SYS context, records `millis()` and calls `set_timeout` or `defer`; the timeout
logs the elapsed time and loop count delta. Drive with an aioesphomeapi script (`subscribe_logs` plus
`button_command`). Build the same yaml twice with different names, one per tree.

## interval startup_delay and control from lambdas (#21799)

`scripts/interval/interval-common.yaml` has plain 1 s and 2.5 s intervals, a 1 s interval with `startup_delay: 5s`, a
3 s one with `startup_delay: 500ms`, and a 15 s control interval (`startup_delay: 0s`). The control interval
changes the plain 1 s interval to 500 ms with `id(i_plain).set_update_interval(500)` and `start_poller()`, then
stops it and the 5 s delayed one with `stop_poller()`. Every run logs `millis()`. `run.sh LABEL` flashes a D1 mini,
captures 40 s from boot and runs `ivsum.py`, which prints the run count, first run after boot and gaps per interval.

- Check that each delayed interval's first run comes at or after its delay, that the gaps equal the interval, that
  the 500 ms change takes effect, and that nothing runs after a stop.
- The first run of an interval without a delay falls at a different time on every boot (the scheduler spreads first
  runs), so do not compare those offsets between builds.
- `main.cpp` shows the class each interval gets (`IntervalTrigger` or `DelayedIntervalTrigger` on #21799).
- Results: https://github.com/esphome/esphome/pull/21799#issuecomment-6516798398

## Freelist trim after boot (ratgdo/esphome-ratgdo#705)

10 s after setup the scheduler frees its item pool and shrinks its `to_add_` and `items_` vectors
(`SCHEDULER_FREELIST_TRIM_DELAY_MS` in `application.cpp`). The first burst of timers after that allocates new
items and regrows the vectors once, so heap or timing measurements should skip the first run after boot.

## RP2 scheduler lock under IRQ and lwIP load (#22688)

`scripts/rp2_sched_lock/` (README there). The `irq_sched_stress` external component calls `defer()` and `set_timeout()`
from a 300 us pico-sdk repeating timer while the main loop does the same; the removed item race integration fixture
runs on the board as an API action. `flow.sh` runs the actions, API connect churn (`../api/connstress.py`), REST POST
churn and both together, then the actions again, and fails on a failed action, a failed connstress 500x2 or a reboot.
Judge by counts, not order: RP2 is `ESPHOME_THREAD_SINGLE`, so `defer()` order is not FIFO on any build. Keep
`debug_scheduler` off, it logs from the IRQ. Dev before #22688 failed the defer count on the Pico W; the PR passed.
`looptime.sh` compares the 16 ms interval gaps with the API and page loads running between two builds.

## SchedulerCallback inline and boxed callbacks (#23420)

Kit `scripts/sched_cb/`: external component `schtest` plus `common.yaml` (delay scripts with a long string, an int
and no argument, an interval with a delay, one API button per `rx` case). After `start_ms` it runs the cases (inline
8 and 4 byte captures, a long string, a `shared_ptr` whose `use_count` must be 1 when it runs and which must be freed
after the item is recycled, `std::function` passed as rvalue and lvalue, `uint64_t` and `double` captures, 12 and 16
byte intervals, a mutable interval), each logged with its size, `fits_inline` and the heap and `operator new` calls of
the set call. Then a cycle bench of `set_timeout` plus execution through direct `App.scheduler.call()` (`bench:`),
then a soak (`soak_s:`): a re-armed named timeout with a boxed capture, `SCHEDULER_DONT_RUN` with a `shared_ptr`
capture, and a worker task deferring 2000 boxed callbacks/s (about 1000/s on BK72xx, whose tick is 2 ms). `sum.py run-*.txt` prints one line per capture; its
`timing` check fails when a case timeout fires early, an interval period is over 50 ms short, or any is over 500 ms
late.
Per-run files: `example-esp32.yaml`, `example-esp8266.yaml` and `example-host.yaml`; for RP2040, LibreTiny and
nRF52 swap the platform block (nRF52 and a board without Wi-Fi also `!remove` `wifi`, `api`, `ota` and
`web_server`). Copy the whole kit directory (with `components/`), not only a per-run file; `secrets.yaml` needs
`wifi_ssid` and `wifi_password` even for a run that removes `wifi` (any value). Serial captures use
`serial_capture.py --baud 460800` to match `common.yaml`. A board reached only over OTA and the API needs
`start_ms: 45000`, so the cases run after a log client is connected; capture with `scripts/ble_conn_interval/apilogcap.py HOST SECONDS OUT` into a new `OUT` file per run (it
appends, so a reused file keeps the last run's `RXDONE` and `soak_end`).

- The worker is a FreeRTOS task on ESP32 and LibreTiny (stack in bytes on ESP-IDF, in words on LibreTiny), a Zephyr
  `k_thread` on nRF52 and a `std::thread` on host; RP2 and ESP8266 have none. BK72xx (ARMv5) has no atomic
  read-modify-write, so the task counters are single-writer, not `std::atomic`. `operator new` counting (`call_allocs`,
  `live=` in the HEAP lines) is on for ESP32, host and Zephyr, off under ASan; `-1` means not measured. RP2 adds
  `mallinfo()` `used=` and `arena=` to the HEAP and `RXSUM` lines, since its free heap barely moves.
- Before #23433, `debug_scheduler: true` plus a `logger: on_message:` that schedules (a script with a 20 ms delay)
  deadlocked the ESP32 loopTask at boot (task WDT, CPU1 idle): debug logs were written under the scheduler mutex.
  With `debug_scheduler` the main loop cannot drain 2000 cross-task defers/s; the kit's task sleeps 50 ms per round
  there.
- ESP32 cycle counts for boxed callbacks depend on heap layout (3k to 9k for the same build on different boots):
  repeat runs, alternating builds.
- Release builds: every 32-bit GCC (10.3, 12.2, 15.2, 16.1) gives the same inline/boxed split; host 64-bit has a
  24-byte slot. Flash was 300 to 730 B smaller per platform, RAM the same. For "identical" claims compare `objdump -d`
  of the ELFs: log `__LINE__` constants and the build timestamp differ.
- `interval:` with `startup_delay: 200s` and `interval: 200s` first runs at about 400 s (start poller, then one
  interval).

## Capture destructors that call the scheduler (#23428, #23433, #23434)

`rx: N` in `scripts/sched_cb/` runs seven cases per cycle instead of the soak; a (four) and b to e (eight each) hold
`shared_ptr` captures whose destructor schedules a named 300 ms timeout: a, cancelled in the heap and popped at the top; b, cancelled while
still in `to_add_`; c, eight cancelled in the heap (full cleanup); d, freed after the timeout ran; e, named defer; x, the
destructor cancels another timeout and an interval; o, `SCHEDULER_DONT_RUN` whose destructor reschedules its own key.
`RXSTART` opens the run, `RXSUM` every 5 cycles gives kept/expected and fails per case; `sum.py` prints the last one,
counts `RX case=` verdicts and flags a missing `RXSUM` or `RXDONE`, or a button case with no verdict (`NO VERDICT`). The `RX a` ... `RX o` buttons run one case, for
builds that deadlock in the loop; they are rejected (logged) while a case runs or when `rx:` is set.

- Without #23428 (which moves the capture destruction outside the lock; with it all seven cases should pass), a
  capture whose destructor calls the scheduler is unsupported, except case o, which must pass: ESP32 deadlocks on
  the other paths; ESP8266 and RP2 (no-op lock) lose all `to_add_` cases and about 87 % of the bulk ones, leaking
  about 300 B per cycle. Cancelling while in `to_add_` pushes into `to_add_` inside the range-for of
  `process_to_add_slow_path_`, then `clear()` drops it;
  in the heap, `full_cleanup_removed_items_` recycles items whose stale pointers are still in `items_` past the write
  index, so the nested `set_timeout`'s cancel scan finds a reused item.
- A cancelled timer below the heap top is freed only when it reaches the top or 5 cancels accumulate, so its
  destructor can run seconds late (all heads). With `App.set_loop_interval(5000)` a 2 s timer scheduled from such a
  destructor fired up to one loop interval late. `idle_loop_ms: 5000` runs only that check, 8 s after boot: ten
  rounds of a 700 ms timer whose capture's destructor schedules a 2 s timer, each logged as
  `IDLE mode=<m> n=<n> late_ms=<ms>`, then `IDLEDONE`. `idle_mode: 1` destroys the capture after its timer ran;
  `idle_mode: 2` cancels a long timer from `loop()` and also logs how long after the cancel the destructor ran. Add
  `interval: !remove` to the run's config: the 2 s and 5 s intervals in `common.yaml` wake the loop and hide a late
  timer. Like the `rx` cases it needs #23428 on ESP32 and host: without it the first destructor deadlocks the loop
  (seen on a dev host build right after `IDLE destructor ran ... after the cancel`).

## Heap low-water under MQTT bursts and boxed callbacks (#23428)

Kit `scripts/sched_cb/burst/`: external component `hbm` plus `common.yaml` (MQTT `on_message` on `<tp>/b` with two
`delay:` steps and a parallel script with a string argument, a queued script, a 50 ms interval with a delay chain) and
`example-esp8266.yaml` / `example-esp32c3.yaml` (LibreTiny: swap the platform block). `hbm` calls `sample()` from the
callbacks themselves, inside `Scheduler::call()`, so the low-water mark includes callables that are only freed at the
end of the pass; sampling in `loop()` alone never sees that peak. It reads the scheduler's private
`scheduler_item_pool_size_` and `scheduler_item_pool_head_` through an explicit-instantiation member-pointer trick, so
the scheduler is unchanged; `pend` (pool size minus the pool list length) counts recycled items still waiting to be
released, non-zero only on a build that defers the release. The pool size counter exists only with
`esphome: debug_scheduler: true` (add it to measure `pend`); without it `pool` is the list length and `pend` stays 0.
Commands on `<tp>/cmd`: `rep`, `win` (report and reset the window), `chain PAR/s QUE/s SECONDS`, `wave N GENS SIZE`,
`cancel N SIZE`, `defer N SIZE`, `rearm N SIZE` (sets N named timeouts twice, so the second set replaces pending ones)
and `cxs N SIZE` (N named boxed timeouts cancelled by a timeout that schedules N new boxed 1 ms ones, so one pass
recycles the cancelled set while the new set allocates).

- Start the broker from `mosquitto.conf` (port 18849, no queue limits) and put its address in `secrets.yaml` as
  `mqtt_broker`. `run.sh NAME YAML PORT esp|bk|bw BROKER [drive.py options]` builds and flashes, captures the serial
  log, waits for the broker connection and three report lines, then runs `drive.py`: phase a, bursts
  (`--bursts NxSIZE,...` for `--mqtt-s`); b, the script chain; c, the worst cases (`--waves "cmd;cmd"`,
  `--wave-reps`). Burst, chain and worst-case RESULT rows carry `resets=`, and `ana.py` leaves rows that crossed
  a reboot out of the low-water and drop figures; a WIN probe with no reply (`NOREPLY`) or an unacknowledged
  workload command (`NOACK`) is counted in `END` and fails the run. For a fresh-boot worst-case run per build use
  `CAPS=420` with `--phases c --wave-reps 3`.
- `ana.py res-*.txt` prints per-step tables (runs, resets, low-water median and lowest, smallest block, pool and
  pending maxima). `ana.py --drops res-*.txt` prints the heap drop per worst-case step (free just before the command
  minus the low-water), which cancels out the heap history of the boot; `--step STEP` lists every round.
- On the ESP8266 the MQTT client defers every message with a boxed `[this, topic, payload]` capture, so a burst is N
  boxed defers run in one pass. With the release deferred to the end of the pass, every one of them (and each
  SchedulerItem) stays allocated while each run allocates two new delay boxes and two new items: dev survived 200 x
  16 B bursts, the deferred-release build ran out of memory from 175 x 16 B. The pool never shrinks after the 10 s
  boot trim, so the extra items stay allocated.
- `drive.py` re-reads the whole capture on every poll; keep captures under a few MB.
