# CANopen SDO client on two ESP32-C3 nodes (#22410)

Two ESP32-C3 devkits with SN65HVD230 transceivers on one bus (wiring in `reference/boards.md`), files in
`scripts/canopen/`; `c3-can.yaml` holds the shared C3 board, logger and bus setup. Check the bus first with
`buscheck.yaml` on both boards (`me: "1"` and `"2"`): each sends a counter every 500 ms and logs TEC/REC every 5 s;
expect 0 errors both ways.

- Server (node B, `nodeb.yaml`): the author's branch https://github.com/mrk-its/esphome/tree/canopen-full,
  `node_id: 0x20`, objects added in an `on_boot` lambda at priority 900 with
  `id(hub).get_od().add_var(index, OD_READ_WRITE [| ODA_STR], ptr, len)` (before the hub's setup, which builds the
  object dictionary). A writable string needs `ODA_STR`; `read_od()` from a lambda shows what the client wrote.
  `slow_object.hpp` makes 0x2003 writes and 0x2004 reads answer after 450 ms, past the client's 300 ms timeout.
- Client harness (`cotest.hpp`): a pool of requests and one callback that checks result, abort code, value or bytes
  and the completion order; the soak logs latency per request kind. Phases are inline functions called from the
  shared `phases` script in `actions2.yaml`, then each suite's own tail; every line starts with `PASS`, `FAIL`,
  `PHASE`, `SUMMARY` or `LAT`. The queue phase makes 17 calls in one lambda (16 accepted, the 17th rejected).
- `nodea.yaml`: the full suite, including NMT stop and start with a raw `0x000` frame and an offline window.
  `nodea-late.yaml`: the action paths in `actions2.yaml` (`on_success`, `on_error`, `on_value`, lambda node ids, an
  absent node) and five rounds of late responses. `pico.yaml`: a Pico 2 W with an MCP2515/TJA1050 module (8 MHz
  crystal, 3V3, SPI0 18/19/16, CS GP17, 2 MHz) as a third node running the same phases. The TJA1050 is rated for
  4.75 to 5.25 V: on 3V3 it is out of spec (it worked on the short bench bus); an SN65HVD230 is a 3.3 V part.
- `drive.py PORT_A PORT_B OUT SECONDS` (150 or more for `nodea.yaml`) captures both boards, resets them, and holds B
  in reset (RTS on, DTR off) 8 s into A's offline phase for 15 s.

Findings:

- Server off while the client sends a request every 250 ms: 3 TIMEOUT (frames still in the TWAI queue), then
  TRANSPORT_ERROR per request, because nobody ACKs the frames. With the Pico on the bus it ACKs everything, so the
  same test gives pure TIMEOUT. NMT stop gives pure TIMEOUT 0x05040000 (frames ACKed, no SDO answer).
- Latency is one main loop pass per frame round trip (about 16 ms expedited, 16 ms per segment).
- Only one SDO client may talk to node 0x20 at a time (the COB-IDs 0x620/0x5A0 are shared).
- Late responses: before e24ea6ce21 the next request on the same object aborted with 0x05040001 every time.
- In a header shared with Arduino builds, call `micros()` and `millis()` after `using esphome::micros;`, never as
  `esphome::micros()`: the Arduino macro turns that into `esphome::esphome::micros()`.

## SDO server block transfer (esphome#23502, esphome#23523)

Kit in `scripts/canopen/block_transfer/`, no host CAN adapter needed: a raw-frame SDO client on C3 B stands in for
python-canopen against the server on C3 A.

- `components/blksrv`: server objects on node 0x20: 0x3000 download sink domain that checks the byte pattern and a
  CRC16 and logs one `SRVDL` line per transfer, 0x3001 u32 upload size, 0x3100 upload source domain.
  `listen_canopen_id` counts the client's stimulus frames (0x1B0 counter) and 0x30 heartbeats on a second local node.
- `components/blkcli`: block and segmented client (expedited only for the 0x3001 size write; no expedited read or
  write steps) built on canbus `send_data` and `add_frame_callback`,
  one `RES` line per step and `SEQ` lines on losses. Plans: `main` (sizes 1000 to 65536 both ways, then faults: a
  dropped or withheld segment, bad CRC, client abort, no end frame, pauses shorter and longer than the block timeout,
  an ignored upload segment), `main32` (the same with upload blocks of 32, then 33 and 127 must be refused with
  0x05040002), `pico` (an MCP2515 server, uploads in blocks of 127: `psrv127`), `pico2` (block size 2: `psrv2`),
  `base` (a server without block transfer must refuse with 0x05040001), `quick`, `loop` (`repeat: 50`), `picoul`,
  `picodl`. `main`, `quick`, `loop` and `picoul` upload in blocks of 127 and need a 127-segment server (`srv127`,
  `psrv127`). `stim: true` adds two counter frames per loop pass and a node 0x30 heartbeat every 100 ms.
- `gen.py` writes the configs (`srv<blk>`, `srv<blk>q` with the default TWAI queues, `h2<blk>` with a second local
  node for the heap per node, `srvstim`, `cli<plan>`, `clistim`, `cliloop`, `psrv<blk>` on a Pico 2 W with an
  MCP2515). `run.sh SRV CLI PORT_A PORT_B SECS OUT` builds and uploads (`-` keeps the image; never for a Pico server,
  which is captured from the boot after its upload), captures both boards from a reset and runs `ana.py`, which pairs
  each download with the server's `SRVDL` line (size, CRC, pattern errors) and exits 1 on a failed step, a mismatch
  or a plan that did not finish (also a server reboot or a lost server port, an unused `SRVDL` line, a stimulus with
  more refused sends than sent frames or one nobody received, including `clistim` against a server without the
  `STIM` line, such as `srv32` instead of `srvstim`). A fault step fails when its fault was never injected.
- `runtime_stats:` gives the longest loop pass (`main_loop active_max`); a component pair timing the loop by setup
  priority does not work, because components do not loop in setup priority order.

Findings (C3 TWAI server with `rx_queue_len: 64`):

- Block size 32 downloads at 6.4 to 7 KB/s, 127 at 10 to 11.6 KB/s, uploads at 8 to 11.5 KB/s; segmented transfer
  runs at about 436 B/s. The block timeout is 720 ms, and a client pause longer than that recovers.
- With esp32_can's default receive queue of 5 every block of 32 loses frames (`rx_missed`) and downloads fall to 57 to
  625 B/s: a server that offers block transfer needs a deeper receive queue.
- An MCP2515 server receives 2 segments per loop pass, so only `sdo_block_size: 2` is loss-free (about 790 B/s both
  ways); 3 and 4 give about 420 B/s, 8 about 250, 32 about 80 to 98 and 127 about 26 B/s. Each refused send logs
  `send ... failed with error 2`.
- The server buffer is max(32, size * 7 + 2) bytes: heap per node on the C3 +16, +208 and +880 bytes at block size 2,
  32 and 127, about the same on the RP2350; static RAM unchanged on the C3 and the RP2040, +68 bytes on the ESP8266
  (CRC16 tables).

## MCP2515 send order (esphome#23513)

- Equal-priority TX buffers leave the MCP2515 highest-numbered first, so a 3-frame burst left as 1, 3, 2 at
  250 kbit/s (also 2, 3, 1 at 10 kbit/s) before the fix, and a back-to-back stream lost one frame per stream that
  turned up much later (held in a buffer for over 0.8 s). Block uploads from an MCP2515 server then barely moved
  (about 60 B/s); with the fix they run in order at 1.1 to 1.2 KB/s.
- Count order per burst on the receiver with a sequence bitmap (missing, duplicate, out of order), and send a
  higher-priority flood from a third node to see whether the sender starves it.
- A W log line per refused send at 460800 baud stalls a flooding C3; set `logs: canbus: ERROR` there.
