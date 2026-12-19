"""Haier hOn air conditioner simulator for ESPHome's `haier` climate (protocol: hOn).

Talks the hOn UART protocol (9600 8N1, FF FF framed, sum8 + CRC-16/ARC) on a serial port wired to the DUT's
UART, answers the handshake (device version, device id), status and Big Data requests, alarm status requests,
management information and network status reports, applies group (60 01) and single parameter (5D xx)
control frames to a state model and answers with the new status. Every frame is decoded into the log.

Use it as a library (HonSim) from a driver, or run it alone:  hon_sim.py PORT SECONDS LOG
"""

from __future__ import annotations

import pathlib
import threading
import time

import serial

SEP = 0xFF
POST = 0x55
# fmt: off
FT = {
    0x01: "CONTROL", 0x02: "STATUS", 0x03: "INVALID", 0x04: "ALARM_STATUS", 0x05: "CONFIRM", 0x06: "REPORT",
    0x09: "STOP_FAULT_ALARM", 0x61: "GET_DEVICE_VERSION", 0x62: "GET_DEVICE_VERSION_RESPONSE",
    0x70: "GET_DEVICE_ID", 0x71: "GET_DEVICE_ID_RESPONSE", 0x73: "GET_ALARM_STATUS",
    0x74: "GET_ALARM_STATUS_RESPONSE", 0xF7: "REPORT_NETWORK_STATUS", 0xFC: "GET_MANAGEMENT_INFORMATION",
    0xFD: "GET_MANAGEMENT_INFORMATION_RESPONSE",
}
PARAMS = {
    0x01: "AC_POWER", 0x02: "SET_POINT", 0x03: "VERTICAL_SWING_MODE", 0x04: "AC_MODE", 0x05: "FAN_MODE",
    0x07: "USE_FAHRENHEIT", 0x09: "DISPLAY_STATUS", 0x0A: "TEN_DEGREE", 0x0B: "HEALTH_MODE",
    0x0C: "HORIZONTAL_SWING_MODE", 0x0D: "SELF_CLEANING", 0x16: "BEEPER_STATUS", 0x17: "LOCK_REMOTE",
    0x19: "QUIET_MODE", 0x1A: "FAST_MODE", 0x1B: "SLEEP_MODE",
}
VSWING = {0x00: "0", 0x01: "HEALTH_UP", 0x02: "MAX_UP", 0x03: "HEALTH_DOWN", 0x04: "UP", 0x06: "CENTER",
          0x08: "DOWN", 0x0A: "MAX_DOWN", 0x0C: "AUTO", 0x0E: "AUTO_SPECIAL"}
MODES = {0: "AUTO", 1: "COOL", 2: "DRY", 3: "HEALTHY_DRY", 4: "HEAT", 5: "ENERGY_SAVING", 6: "FAN"}
# HaierPacketControl bit fields: name -> (byte, shift, width)
CTRL = {
    "set_point": (0, 0, 8), "vswing": (1, 0, 4), "fan_mode": (2, 0, 3), "special_mode": (2, 3, 2),
    "ac_mode": (2, 5, 3), "ten_degree": (4, 0, 1), "display": (4, 1, 1), "half_degree": (4, 2, 1),
    "steri_clean": (4, 7, 1), "power": (5, 0, 1), "health": (5, 1, 1), "electric_heating": (5, 2, 1),
    "fast": (5, 3, 1), "quiet": (5, 4, 1), "sleep": (5, 5, 1), "lock_remote": (5, 6, 1), "beeper_off": (5, 7, 1),
    "hswing": (7, 0, 3),
}
SINGLE_TO_FIELD = {
    0x01: "power", 0x02: "set_point", 0x03: "vswing", 0x04: "ac_mode", 0x05: "fan_mode", 0x09: "display",
    0x0A: "ten_degree", 0x0B: "health", 0x0C: "hswing", 0x17: "lock_remote", 0x19: "quiet", 0x1A: "fast",
    0x1B: "sleep", 0x16: "beeper_off",
}
# HaierPacketBigData: name -> (byte, shift, width)
BIG = {
    "indoor_coil": (2, 0, 8), "compressor_frequency": (7, 0, 8), "outdoor_fan": (10, 0, 2), "defrost": (10, 2, 2),
    "compressor": (11, 0, 2), "indoor_fan": (11, 2, 2), "four_way_valve": (11, 4, 2),
}
DEVICE_VERSION = bytes(
    b"E++2.18\00017062600" + bytes([0xF1, 0, 0]) + b"17052600" + bytes([0x01]) + b"U-AC\0\0\0\0"
    + bytes([0x00, 0x04, 0x5B])
)
DEVICE_ID = bytes([0x20, 0x20, 0x62, 0x84, 0x20, 0xD2, 0x85, 0x34, 0x02, 0x12, 0x71, 0xFB, 0xE0, 0xF4, 0x0D, 0x00,
                   0x00, 0x00, 0x82, 0x0C, 0xC8, 0x1B, 0xF1, 0x3C, 0x46, 0xAB, 0x92, 0x5B, 0xCE, 0x95, 0x77, 0xC0,
                   0x04])
# fmt: on


def crc16_arc(data: bytes) -> int:
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def escape(data: bytes) -> bytes:
    return data.replace(b"\xff", b"\xff\x55")


def encode(ftype: int, data: bytes, use_crc: bool = True) -> bytes:
    body = bytes([8 + len(data), 0x40 if use_crc else 0, 0, 0, 0, 0, 0, ftype]) + data
    chk = (sum(body) + POST * body.count(SEP)) & 0xFF
    tail = bytes([chk])
    if use_crc:
        crc = crc16_arc(body)
        tail += bytes([crc >> 8, crc & 0xFF])
    return b"\xff\xff" + escape(body) + escape(tail)


def get_field(buf: bytearray, spec: tuple[int, int, int]) -> int:
    byte, shift, width = spec
    return (buf[byte] >> shift) & ((1 << width) - 1)


def set_field(buf: bytearray, spec: tuple[int, int, int], value: int) -> None:
    byte, shift, width = spec
    mask = ((1 << width) - 1) << shift
    buf[byte] = (buf[byte] & ~mask) | ((value << shift) & mask)


def describe_ctrl(c: bytes) -> str:
    f = {k: get_field(bytearray(c), v) for k, v in CTRL.items()}
    return (
        f"power={f['power']} mode={MODES.get(f['ac_mode'], f['ac_mode'])} sp={f['set_point'] + 16} "
        f"quiet={f['quiet']} fast={f['fast']} sleep={f['sleep']} ten={f['ten_degree']} "
        f"vswing={VSWING.get(f['vswing'], hex(f['vswing']))}(0x{f['vswing']:X}) hswing={f['hswing']} "
        f"fan={f['fan_mode']} health={f['health']}"
    )


class Parser:
    """Byte stream to (type, data, use_crc) frames; resyncs on FF FF and drops bad checksums."""

    def __init__(self, log) -> None:
        self.buf = bytearray()
        self.log = log

    def feed(self, data: bytes) -> list[tuple[int, bytes, bool]]:
        self.buf += data
        out = []
        while True:
            i = self._find_start()
            if i < 0:
                self.buf = self.buf[-1:] if self.buf[-1:] == b"\xff" else bytearray()
                return out
            del self.buf[:i]
            res = self._try_parse()
            if res is None:
                return out
            consumed, frame = res
            del self.buf[:consumed]
            if frame is not None:
                out.append(frame)

    def _find_start(self) -> int:
        i = 0
        while True:
            i = self.buf.find(b"\xff\xff", i)
            if i < 0:
                return -1
            if i + 2 < len(self.buf) and self.buf[i + 2] in (POST, SEP):
                i += 1
                continue
            return i

    def _try_parse(self):
        b = self.buf
        if len(b) < 3:
            return None
        size = b[2]
        if size < 8:
            self.log(f"WARN size byte {size} below 8: {b[:12].hex(' ')}")
            return 2, None
        pos = 2
        raw = bytearray()
        need_body = size  # header (8) + data, unescaped
        while len(raw) < need_body:
            if pos >= len(b):
                return None
            c = b[pos]
            if c == SEP:
                if pos + 1 >= len(b):
                    return None
                if b[pos + 1] != POST:
                    self.log("WARN frame cut by a new separator")
                    return pos, None
                pos += 1
            raw.append(c)
            pos += 1
        use_crc = bool(raw[1] & 0x40)
        tail = bytearray()
        while len(tail) < (3 if use_crc else 1):
            if pos >= len(b):
                return None
            c = b[pos]
            if c == SEP:
                if pos + 1 >= len(b):
                    return None
                if b[pos + 1] != POST:
                    self.log("WARN frame cut by a new separator")
                    return pos, None
                pos += 1
            tail.append(c)
            pos += 1
        chk = (sum(raw) + POST * raw.count(SEP)) & 0xFF
        if chk != tail[0]:
            self.log(f"WARN bad checksum {tail[0]:02X} != {chk:02X} in {raw.hex(' ')}")
            return pos, None
        if use_crc and crc16_arc(bytes(raw)) != (tail[1] << 8 | tail[2]):
            self.log(f"WARN bad CRC in {raw.hex(' ')}")
            return pos, None
        return pos, (raw[7], bytes(raw[8:]), use_crc)


class HonSim:
    def __init__(self, port: str, log_path: str, baud: int = 9600) -> None:
        self.ser = serial.Serial()
        self.ser.port = port
        self.ser.baudrate = baud
        self.ser.timeout = 0.02
        self.ser.dtr = False  # keep the auto-reset circuit released
        self.ser.rts = False
        self.logf = pathlib.Path(log_path).open("a", encoding="utf-8", buffering=1)  # noqa: SIM115
        self.t0 = time.monotonic()
        self.lock = threading.RLock()
        self.parser = Parser(self._parse_warn)
        self.ctrl = bytearray(10)
        set_field(self.ctrl, CTRL["set_point"], 25 - 16)
        set_field(self.ctrl, CTRL["vswing"], 0x0C)
        set_field(self.ctrl, CTRL["fan_mode"], 5)
        set_field(self.ctrl, CTRL["display"], 1)
        set_field(self.ctrl, CTRL["hswing"], 7)
        self.sens = bytearray(18 + 4)
        self.sens[0] = 24 * 2  # room 24 C
        self.sens[2] = 30 + 64  # outdoor 30 C
        self.sens[5] = 3
        self.big = bytearray(14)
        set_field(self.big, BIG["indoor_coil"], (12 + 20) * 2)  # 12 C coil
        self.alarms = bytearray(8)
        self.events: list[tuple[float, str, object]] = []
        self.counts: dict[str, int] = {}
        self.first_alarm_unsolicited = (
            False  # send an alarm frame before the first alarm request is answered
        )
        self.mute_alarm_requests = False
        self.mute_all = False  # drop every frame, as if the unit stopped answering
        self._sent_first_unsolicited = False
        self._stop = threading.Event()

    # logging and bookkeeping
    def now(self) -> float:
        return time.monotonic() - self.t0

    def log(self, text: str) -> None:
        self.logf.write(f"{self.now():9.3f} {text}\n")

    def _parse_warn(self, text: str) -> None:
        self.log(text)
        self.event("bad_frame")

    def event(self, kind: str, info: object = None) -> None:
        with self.lock:
            self.events.append((self.now(), kind, info))
            self.counts[kind] = self.counts.get(kind, 0) + 1

    # transport
    def start(self) -> None:
        self.ser.open()
        self.ser.reset_input_buffer()
        self.th = threading.Thread(target=self._run, daemon=True)
        self.th.start()

    def stop(self) -> None:
        self._stop.set()
        self.th.join(2)
        self.ser.close()

    def _run(self) -> None:
        while not self._stop.is_set():
            try:
                data = self.ser.read(256)
            except Exception as e:  # noqa: BLE001
                self.log(f"ERROR reading serial, simulator stopped: {e!r}")
                self.event("error", repr(e))
                return
            if data:
                for ftype, payload, use_crc in self.parser.feed(data):
                    try:
                        self._handle(ftype, payload, use_crc)
                    except Exception as e:  # noqa: BLE001
                        self.log(f"ERROR handling frame: {e!r}")
                        self.event("error", repr(e))

    def send(
        self, ftype: int, data: bytes = b"", use_crc: bool = True, note: str = ""
    ) -> None:
        self.ser.write(encode(ftype, data, use_crc))
        self.log(
            f"TX {FT.get(ftype, hex(ftype))} {data.hex(' ')}{'  ' + note if note else ''}"
        )

    def status_payload(self, subtype: int) -> bytes:
        body = bytes(self.ctrl) + bytes(self.sens)
        if subtype == 0x7D01:
            body += bytes(self.big)
        return subtype.to_bytes(2, "big") + body

    def _handle(self, ftype: int, d: bytes, use_crc: bool) -> None:
        name = FT.get(ftype, hex(ftype))
        with self.lock:
            if self.mute_all:
                self.log(f"RX {name} {d.hex(' ')} (muted, no answer)")
                self.event("muted", ftype)
                return
            if ftype == 0x61:
                self.log(f"RX {name} {d.hex(' ')}")
                self.event("version")
                self.send(0x62, DEVICE_VERSION, use_crc)
            elif ftype == 0x70:
                self.log(f"RX {name}")
                self.event("device_id")
                self.send(0x71, DEVICE_ID, use_crc)
                if self.first_alarm_unsolicited and not self._sent_first_unsolicited:
                    self._sent_first_unsolicited = True
                    time.sleep(0.05)
                    self.send_alarm_unsolicited("first alarm packet after boot")
            elif ftype == 0x01:
                self._control(d, use_crc)
            elif ftype == 0x73:
                self.log(f"RX {name}")
                self.event("alarm_request")
                if not self.mute_alarm_requests:
                    self.send(
                        0x74,
                        b"\x0f\x5a" + bytes(self.alarms),
                        use_crc,
                        f"alarms={self.alarm_codes()}",
                    )
            elif ftype == 0x05:
                self.log(f"RX {name}")
                self.event("confirm")
            elif ftype == 0x09:
                self.log(f"RX {name}")
                self.event("stop_alarm")
                self.send(0x05, b"", use_crc)
            elif ftype == 0xF7:
                self.log(f"RX {name} {d.hex(' ')}")
                self.event("network_status", d.hex())
                self.send(0x05, b"", use_crc)
            elif ftype == 0xFC:
                self.log(f"RX {name} {d.hex(' ')}")
                self.event("management")
                self.send(0xFD, bytes(6), use_crc)
            else:
                self.log(f"RX {name} {d.hex(' ')} (answered INVALID)")
                self.event("unknown", ftype)
                self.send(0x03, b"\x00\x00", use_crc)

    def _control(self, d: bytes, use_crc: bool) -> None:
        sub = int.from_bytes(d[:2], "big")
        if sub in (0x4D01, 0x4DFE):
            kind = "status_request" if sub == 0x4D01 else "bigdata_request"
            self.event(kind)
            st = 0x6D01 if sub == 0x4D01 else 0x7D01
            self.log(
                f"RX CONTROL {sub:04X} ({kind}) -> {describe_ctrl(self.ctrl)}"
                + (
                    f" | big compressor={get_field(self.big, BIG['compressor'])} "
                    f"defrost={get_field(self.big, BIG['defrost'])}"
                    if st == 0x7D01
                    else ""
                )
            )
            self.send(0x02, self.status_payload(st), use_crc, "")
        elif sub == 0x6001:
            c = d[2:]
            if len(c) != 10:
                # a wrong size would resize the state model; keep it and leave the DUT unanswered
                self.log(f"WARN group size {len(c)}, ignored: {c.hex(' ')}")
                self.event("unknown_control", f"group size {len(c)}")
                return
            self.log(f"RX CONTROL 6001 GROUP {c.hex(' ')} :: {describe_ctrl(c)}")
            self.event("group", describe_ctrl(c))
            self.ctrl[:] = c
            # the AC reports its own beeper bit as 0
            set_field(self.ctrl, CTRL["beeper_off"], 0)
            self.send(
                0x02, self.status_payload(0x6D5F), use_crc, describe_ctrl(self.ctrl)
            )
        elif (sub & 0xFF00) == 0x5D00:
            p = sub & 0xFF
            val = int.from_bytes(d[2:4], "big") if len(d) >= 4 else None
            pname = PARAMS.get(p, hex(p))
            field = SINGLE_TO_FIELD.get(p)
            if field is None or val is None or val >> CTRL[field][2]:
                # still answered, like a real unit, but flagged as ?NAME=val in the step line
                self.log(f"WARN RX CONTROL {sub:04X} SINGLE {pname}={val} not applied")
                self.event("unknown_control", f"{pname}={val}")
            else:
                self.log(f"RX CONTROL {sub:04X} SINGLE {pname}={val}")
                self.event("single", (pname, val))
                set_field(self.ctrl, CTRL[field], 0 if p == 0x16 else val)
            self.send(
                0x02, self.status_payload(0x6D01), use_crc, describe_ctrl(self.ctrl)
            )
        else:
            self.log(f"RX CONTROL {d.hex(' ')} (unknown subcommand, answered INVALID)")
            self.event("unknown_control", d.hex())
            self.send(0x03, b"\x00\x00", use_crc)

    # driver API
    def set_ctrl(self, **fields: int) -> None:
        """Change the AC state the way the IR remote would; the DUT sees it on its next status poll."""
        with self.lock:
            for k, v in fields.items():
                set_field(self.ctrl, CTRL[k], v)
            self.log(f"SIM set {fields} -> {describe_ctrl(self.ctrl)}")

    def get_ctrl(self, name: str) -> int:
        with self.lock:
            return get_field(self.ctrl, CTRL[name])

    def set_big(self, **fields: int) -> None:
        with self.lock:
            for k, v in fields.items():
                set_field(self.big, BIG[k], v)
            self.log(f"SIM big {fields}")

    def set_room(self, celsius: float) -> None:
        with self.lock:
            self.sens[0] = int(celsius * 2)

    def set_alarm_codes(self, codes: list[int]) -> None:
        with self.lock:
            self.alarms[:] = bytes(8)
            for code in codes:
                self.alarms[7 - code // 8] |= 1 << (code % 8)
            self.log(f"SIM alarms {codes} -> {self.alarms.hex(' ')}")

    def alarm_codes(self) -> list[int]:
        return [i for i in range(64) if self.alarms[7 - i // 8] & (1 << (i % 8))]

    def send_alarm_unsolicited(self, note: str = "") -> None:
        with self.lock:
            self.event("alarm_unsolicited", self.alarm_codes())
            self.send(
                0x04,
                b"\x0f\x5a" + bytes(self.alarms),
                True,
                f"UNSOLICITED alarms={self.alarm_codes()} {note}",
            )

    def wait_event(self, kind: str, after: float, timeout: float, pred=None):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            with self.lock:
                for t, k, info in self.events:
                    if k == kind and t >= after and (pred is None or pred(info)):
                        return t, info
            time.sleep(0.05)
        return None

    def events_since(
        self, after: float, kinds: tuple[str, ...]
    ) -> list[tuple[float, str, object]]:
        with self.lock:
            return [e for e in self.events if e[0] >= after and e[1] in kinds]


if __name__ == "__main__":
    import sys

    sim = HonSim(sys.argv[1], sys.argv[3])
    sim.start()
    time.sleep(float(sys.argv[2]))
    alive = sim.th.is_alive()
    sim.stop()
    print(sim.counts)
    if not alive or "error" in sim.counts:
        raise SystemExit(1)
