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

## Raw frames, heartbeat and EMCY triggers, cancel_sdo (esphome#23266)

- A CAN node only fails a send when nobody ACKs it. While a third node (an MCP2515 in normal mode) is on the bus, a
  node held in reset does not make the others' frames fail; put the third node in `mode: LISTENONLY` (it sniffs and
  logs every retransmission, about 600/s, but does not ACK) or take it off the bus. Alone on the bus, the C3's TWAI
  queue takes 6 frames (5 plus 1 in the controller) and each refused call then blocks about 6 ms at 250 kbit/s.
- A late SDO answer inside the 50 ms guard is dropped; one after the guard, while a new request for the same object
  runs, is taken as that request's reply (SDO has no request id). A fake server that answers with a running counter
  shows which request a reply answered. The CANopenNode server, blocked in a handler, still sends its reply after the
  client's abort.
- Frame listeners are an intrusive list (`static canopen::FrameListener fl{id, mask, cb, ctx};
  hub->add_frame_listener(fl);`). Check that adding the same listener twice, or from its own callback, is ignored: a
  listener that points to itself hangs the frame dispatch and the task watchdog resets the device on every boot.
- In a header shared with Arduino builds, call `(esphome::millis)()` and plain `delay()`: the Arduino macros turn
  `esphome::millis()` and `esphome::delay()` into `esphome::esphome::...`.

## CANopen node: NMT, heartbeat, SDO server, local nodes (esphome#23299, esphome#23327)

- Heartbeat period is the interval plus one loop pass (1008, 5008, 304 ms); the first heartbeat comes about 500 ms
  after the boot-up message. Reset node reboots the whole device 60 ms after its queued frames are out, at most
  140 ms after the command (`RESET_TX_GRACE_MS` plus `RESET_FLUSH_EXTRA_MS`); reset communication only logs. A
  STOPPED node's SDO server is silent (client TIMEOUT 0x05040000) and its own client rejects requests;
  `get_nmt_state()` is `unknown` in `on_boot` at priority -100.
- A write reply echoes the written value: a check that expects 0 from a write fails on the script, not the node.
- A local own-id SDO read finishes in one loop pass, so `cancel_sdo()` only reaches it while queued; a local
  `write_sdo_data` moves one 7-byte segment per pass, so cancel a 4000-byte own-id write 300 ms in to hit the
  in-flight path.
- Node monitoring: OFFLINE comes at the heartbeat timeout plus about 10 ms. Monitoring continues while the own node is
  STOPPED (getters keep their values, OFFLINE still fires, no new ONLINE on start). A boot-up message gives only
  RESET; `get_node_state()` is UNKNOWN until the next heartbeat.
- With a deep TWAI queue (`tx_queue_len: 32`) the reboot after an NMT reset_node comes about 90 ms after the command,
  so queued frames behind it (7 at 10 kbit/s, 13 at 20 kbit/s) and an NMT to all nodes are lost; with the default
  queue of 5 all frames get out at 10 to 500 kbit/s.
- To clear a counter kept in NVS between boots, erase the nvs partition, not 0x9000 (otadata). On a 4 MB IDF build
  without custom partitions it is at 0x390000 (size 0x70000); otherwise take it from the boot log's partition table.
- `id: off` in YAML is the boolean false; give globals other names.
- Check a config round trip: run `esphome config` on a file, strip the INFO and WARNING lines, and run `esphome config`
  on the output again.

## OD handlers, write_od/read_od and the profile API (esphome#23440)

Kit in `scripts/canopen/od_handlers/` for two C3 boards (`c3-node.yaml` adds deeper TWAI queues and a status line to
`../c3-can.yaml`):

- `components/odtest`: OdObject handlers on a node, set up before the hub (setup priority HARDWARE - 0.5) and logging
  every call with index, sub, offset, size and count. Objects: 0x2100 logged u32, 0x2101 120-byte buffer, 0x2102
  returns error results by written value, 0x2103 read only, 0x2104 and 0x2108 plain OdObject, 0x2105 domain without
  storage (reads generate 300 bytes, writes are summed), 0x2106 write only, 0x2107 record, 0x2109 handler set before
  its entry. 28 local `write_od`/`read_od` checks (`CHK` lines, 3 before the hub's setup, 25 one second after boot).
  Trigger frames on 0x7E3: 1 sends EMCY from 0xA0/0xA1/0xB0, 2 and 3 a raw boot-up 0x720/0x721, 9 a handler and
  storage summary. `bad: missing|dup` and `overflow: N` are the negative cases.
- `components/proftest`: a `Component, CANopenNode` subclass (the CANopenNode subobject is not at offset 0, so
  `from_context()` is exercised). The instance with `driver: true` runs a 29-step timeline: SDO expedited, segmented
  and domain, handler error results to abort codes, access rights, routing to a second local node, TIMEOUT to an
  absent node, custom context, cancel (queued and in flight), NMT hooks, EMCY filter, raw boot-up, `PHASE hold-b`,
  reset_node. Results are `CHK ... PASS|FAIL` lines and a `PHASE done pass= fail=` line.
- `node-a.yaml` (node 0x10, the driver; heartbeat_clients 0x20 3 s and 0x21 1 s against register_node timeouts
  1500 and 2500 ms, so the shorter one wins both ways), `node-b.yaml` (two local nodes 0x20 and 0x21, so per-node
  filtering needs no third board; `-s bad missing|dup`, `-s overflow 8`), `pico-third.yaml` (an MCP2515 node 0x30 with
  a heartbeat and a raw EMCY every 7 s: the per-node EMCY hooks of 0x20/0x21 must stay at one each).
- `drive.py PORT_A PORT_B OUT SECONDS [--off PORT]` (SECONDS 60 or more) resets B then A, captures both at 460800
  and holds B in reset 4 s after each `PHASE hold-b` line; `--off` keeps a third devkit in reset, off the bus, for the whole run.

Findings worth reusing:

- The CANopenNode SDO server buffer is 32 bytes by default: a 120-byte segmented download reaches `od_write` as
  28/28/28/28/8 with PARTIAL, an upload reads 32/28/28/28/4; a domain (`add_var` with length 0 and nullptr) shows size
  0 until the last chunk, then the total.
- Handlers attach in `finalize()`: a handler for a missing entry or a second handler fails the hub with
  `invalid object dictionary` and `set_object()` before `add_var()` works. `write_od()`/`read_od()` return DEVICE_STATE
  before the hub's setup and on a hub that failed that way, so most local `CHK` lines FAIL in the `bad` and `overflow`
  runs by design.
- `esphome compile --only-generate` is enough to check codegen-only warnings such as on_node_event without
  monitoring.

## Own PDOs and parameter storage (esphome#23460)

- An RPDO shorter than its mapping raises EMCY 0x8210 and is dropped; a longer one is applied. Writing a mapping while
  the PDO is enabled aborts with 0x06010000; a wrong save signature with 0x08000020.
- ESP32 preferences skip unchanged blobs, so a save with nothing changed writes nothing. The stored marker is the
  hash of the defaults, not a version: a reset after the table sync of a later save brings back the new, complete
  table; on the first save, the defaults. RP2 preference records carry an 8-bit CRC over the key, so a marker saved
  under other defaults fails to load.
- OD entries a YAML lambda adds need a `canopen.request_od()` declaration from a component's `to_code`: an entry past
  the declared count logs `OD table full` and fails the hub with `invalid object dictionary`.
