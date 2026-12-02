# tcp_uart with several clients (#21040, #23391, #23392)

[#21040](https://github.com/esphome/esphome/pull/21040) lets several `tcp_uart` clients share one serial device in
turns ([#23391](https://github.com/esphome/esphome/pull/23391) and
[#23392](https://github.com/esphome/esphome/pull/23392) fixed close and accept paths). `scripts/tcp_uart/` puts a
simulated request/reply device behind the server and checks that every reply reaches the client that asked.

- `ext/tcpbridge/`: external component, a consumer of the tcp_uart (`tcp_id`). It reads a 6 byte request, calls
  `hold_turn()` (unless the request says not to), writes it to `dev_uart`, forwards the replies from `dev_uart` back to
  the tcp_uart and calls `release_turn()`. A responder on `resp_uart` (the far end of the wire) answers each request
  with 1 to 3 reply frames. Without `dev_uart` and `resp_uart` it uses an in-memory UART pair, so any board works with
  no wire. `turns: true` only on builds whose tcp_uart has the turn API. It logs `WIRE dev->resp OK resp->dev OK` at
  boot (wire self test) and a `STAT` line every 10 s: done, timeouts, partial drops, handover gap min/avg/max between
  turns, reply bytes dropped because the turn changed (`stale`), heap and lowest heap.
- Frames: request `Q id seq_hi seq_lo flags xor`, reply `A id seq_hi seq_lo k xor` (k = 1..n). Flags: bits 0-1 the
  number of replies (0 means 1), bits 2-3 the reply gap 5/50/250/400 ms, bit 4 no hold, bit 5 hold 300 ms longer.
  Commands `C id seq_hi seq_lo cmd xor`: 1 self-connect from 127.0.0.1 (ESP32, the allow list must reject it),
  2 reset the stats, 3 hold the turn 10 s with no traffic then answer (idle timeout check), 4 stop reading and
  `App.safe_reboot()` in 3 s (a link with unread bytes is closed in `on_shutdown`), 6 report the last self-connect
  (1 closed by the server with a FIN, 2 reset, refused, failed or left open).
- `base.yaml` (package) with `esp32-wire.yaml` (two UARTs crossed through the GPIO matrix, no jumper) and
  `esp8266-wire.yaml` (two jumpers, software serial at 9600); any other board includes `base.yaml` and the same
  `max_connections` extend. Copy or symlink `ext/` next to the top-level config: local external component paths
  resolve from there. The wire files set `max_connections: 4` (`pool2` and `load --n 4` need 4; `turn_timeout`,
  default 100 ms, only above 1) under `- id: !extend tcpu`; drop it for a pre-multiclient baseline. `timeout` needs `timeout: 8s`, and `allow` an `allowed_ips:`
  list that admits the test host but not 127.0.0.1.
- `tcpcli.py HOST [--port P] CMD`:
  - `load --n 4 --dur 300 --flags 1,2,3,5,6 --reply-timeout 10 --reset`: JSON with per client sent, ok, lost, `cross`
    (a reply carrying another client's id), late and dup counts and latency percentiles. `cross` fails the run
    whatever the flags; pass `--cross-ok` on `turns: false` builds, which also skips the hold checks.
  - `pool2`: a holder plus three waiting clients, then a fifth connects; the full pool must close one waiting
    client, never the holder.
  - `allow`, `timeout`, `stopread` (reboot with unread bytes), `churn --count 300` (connects closed half with RST),
    `reset`.

Findings worth checking again:

- ESP8266 and RP2040 (lwIP raw TCP): `close()` that calls `shutdown(SHUT_RDWR)` and then `close()` with unread
  received bytes makes lwIP send RST and free the pcb in the shutdown, so the close runs on a freed pcb (Exception
  9/28/3 in `tcp_segs_free` or `umm`). `stopread` reproduces it on every build that has it; with several clients a
  full pool that closes a waiting client hits it every time (`pool2`).
- ESP32: churn with an RST before the accept gave `Accept failed: 128` (ENOTCONN); the listener was rebuilt after the
  5 s reconnect interval and connects were refused meanwhile.
- No hold (flag 0x10) with reply gaps above `turn_timeout` loses replies by design: `stale` and `lost` rise (`cross`
  only with `turns: false`); with hold, `cross`, `lost` and `stale` stay 0.
