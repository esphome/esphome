"""All-domain web_server REST A/B recorder.

rest_ab.py HOST OUT.jsonl [--no-update] [--sse-out SSE.txt]

Records, for the entities in ents.yaml (one template entity per domain), every
GET /<domain>/<name> and ?detail=all, a fixed sequence of POST actions with a
state readback after each, error cases, the root page and the /events listing.
Each line of OUT is {"step", "method", "url", "code", "body"}; diff two runs
(after `sed s/<name>/X/`) to compare builds. An /events stream stays open during
the action phase; its state and log events go to --sse-out (timestamps masked).
"""

from __future__ import annotations

import argparse
import contextlib
import hashlib
import http.client
import json
import pathlib
import re
import socket
import sys
import threading
import time
from urllib.parse import quote

E = {
    "sensor": ["Temp Sensor"],
    "binary_sensor": ["Door Sensor"],
    "text_sensor": ["Plain Text Sensor", "RGBWW dbg", "RGBW dbg"],
    "switch": ["Relay"],
    "button": ["Bump", "Ring", "Knock"],
    "fan": ["Fan One"],
    "light": ["RGBWW Light", "RGBW Light"],
    "cover": ["Blind"],
    "valve": ["Water Valve"],
    "number": ["Level"],
    "select": ["Mode Select"],
    "text": ["Note"],
    "date": ["Day"],
    "time": ["Clock"],
    "datetime": ["Moment"],
    "climate": ["Thermo", "Thermo2"],
    "lock": ["Front Lock"],
    "alarm_control_panel": ["Alarm"],
    "event": ["Doorbell"],
    "water_heater": ["Boiler"],
    "update": ["Firmware"],
}


def u(domain: str, name: str, action: str | None = None, q: str | None = None) -> str:
    url = f"/{domain}/{quote(name)}"
    if action:
        url += f"/{action}"
    if q:
        url += f"?{q}"
    return url


def steps(spec: str) -> list[tuple[str, str | None]]:
    """'action:query action ...' to (action, query or None) pairs."""
    return [(a, q or None) for a, _, q in (t.partition(":") for t in spec.split())]


class Rec:
    def __init__(self, host: str, out: str) -> None:
        self.host = host
        self.path = pathlib.Path(out)
        self.path.write_text("", encoding="utf-8")
        self.fail = 0
        self.retries = 0  # attempts that failed but were retried; not compared, the ESP8266 drops ~1 in 400

    def write(self, row: dict) -> None:
        with self.path.open("a", encoding="utf-8") as f:
            f.write(json.dumps(row) + "\n")

    def req(self, method: str, url: str, retry: int = 2) -> tuple[int, bytes]:
        for attempt in range(retry + 1):
            try:
                with contextlib.closing(
                    http.client.HTTPConnection(self.host, 80, timeout=8)
                ) as c:
                    c.request(
                        method,
                        url,
                        headers={"Connection": "close", "Content-Length": "0"},
                    )
                    r = c.getresponse()
                    return r.status, r.read()
            except (OSError, http.client.HTTPException) as e:
                if method == "POST" or attempt == retry:
                    self.fail += 1
                    return -1, repr(e).encode()
                self.retries += 1
                time.sleep(1)
        return -1, b""

    def rec(
        self, step: str, method: str, url: str, wait: float = 0.0
    ) -> tuple[int, bytes]:
        code, body = self.req(method, url)
        body_text = body.decode("utf-8", "replace")
        self.write(
            {
                "step": step,
                "method": method,
                "url": url,
                "code": code,
                "body": body_text,
            }
        )
        if wait:
            time.sleep(wait)
        return code, body

    def state(self, step: str, domain: str, name: str) -> None:
        self.rec(step + " >state", "GET", u(domain, name))

    def act(
        self,
        domain: str,
        name: str,
        action: str | None,
        q: str | None = None,
        wait: float = 0.5,
        method: str = "POST",
        extra: list[tuple[str, str]] | None = None,
    ) -> None:
        url = u(domain, name, action, q)
        step = f"{method} {domain}/{name} {action or ''} {q or ''}".strip()
        self.rec(step, method, url, wait)
        self.state(step, domain, name)
        for d, n in extra or []:
            self.state(step, d, n)


class Sse(threading.Thread):
    """Reads /events until stopped; parse() returns its events."""

    def __init__(self, host: str) -> None:
        super().__init__(daemon=True)
        self.host = host
        self.stop = False
        self.raw = b""
        self.error = ""

    def run(self) -> None:
        try:
            sk = socket.create_connection((self.host, 80), timeout=5)
            sk.sendall(
                f"GET /events HTTP/1.1\r\nHost: {self.host}\r\nAccept: text/event-stream\r\n\r\n".encode()
            )
            sk.settimeout(0.5)
            last = time.monotonic()
            while not self.stop:
                try:
                    chunk = sk.recv(4096)
                except TimeoutError:
                    # web_server pings every 10 s, so silence means a reboot or a dead stream
                    if time.monotonic() - last > 35:
                        self.error = "no data for 35 s"
                        break
                    continue
                last = time.monotonic()
                if not chunk:
                    self.error = "" if self.stop else "stream closed early"
                    break
                self.raw += chunk
            sk.close()
        except Exception as e:  # noqa: BLE001
            self.error = repr(e)

    def body(self) -> bytes:
        head, _, rest = self.raw.partition(b"\r\n\r\n")
        if b"chunked" not in head.lower():
            return rest
        out, pos = b"", 0
        while pos < len(rest):
            nl = rest.find(b"\r\n", pos)
            if nl < 0:
                break
            n = int(rest[pos:nl].split(b";")[0], 16)  # a bad header raises
            if n == 0:
                break
            out += rest[nl + 2 : nl + 2 + n]
            pos = nl + 2 + n + 2
        return out

    def parse(self) -> list[tuple[str, str]]:
        text = self.body().decode("utf-8", "replace")
        out = []
        # the last element has no blank line after it: unfinished when the capture stopped
        for block in re.split(r"\r?\n\r?\n", text)[:-1]:
            ev, data = "message", []
            for line in block.splitlines():
                if line.startswith("event:"):
                    ev = line[6:].strip()
                elif line.startswith("data:"):
                    data.append(line[5:].lstrip())
            if data:
                out.append((ev, "\n".join(data)))
        return out


def mask_log(s: str) -> str:
    s = re.sub(r"\x1b\[[0-9;]*m", "", s)
    s = re.sub(r"^\[\d\d:\d\d:\d\d(\.\d+)?\]", "", s)
    return re.sub(r"(\[[A-Z]\]\[[a-z0-9_.]+):\d+(\])", r"\1:N\2", s)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("host")
    ap.add_argument("out")
    ap.add_argument("--no-update", action="store_true")
    ap.add_argument("--sse-out")
    a = ap.parse_args()
    if a.no_update:
        E.pop("update")
    R = Rec(a.host, a.out)

    # Reset to known states (recorded too, so a different reset answer shows up)
    for st in [
        ("switch", "Relay", "turn_off", None),
        ("lock", "Front Lock", "lock", None),
        ("light", "RGBWW Light", "turn_off", None),
        ("light", "RGBW Light", "turn_off", None),
        ("fan", "Fan One", "turn_off", "oscillation=off&speed_level=1"),
        ("cover", "Blind", "set", "position=0&tilt=1"),
        ("valve", "Water Valve", "close", None),
        ("number", "Level", "set", "value=10"),
        ("select", "Mode Select", "set", "option=one"),
        ("text", "Note", "set", "value=start"),
        ("date", "Day", "set", "value=2026-01-02"),
        ("time", "Clock", "set", "value=12:34:56"),
        ("datetime", "Moment", "set", "value=2026-01-02%2012:34:56"),
        (
            "climate",
            "Thermo",
            "set",
            "mode=HEAT&target_temperature=21&fan_mode=LOW&swing_mode=OFF&preset=NONE",
        ),
        (
            "climate",
            "Thermo2",
            "set",
            "mode=HEAT_COOL&target_temperature_low=19&target_temperature_high=24",
        ),
        ("alarm_control_panel", "Alarm", "disarm", "code=1234"),
        (
            "water_heater",
            "Boiler",
            "set",
            "mode=OFF&target_temperature=50&away=false&is_on=true",
        ),
    ]:
        R.rec("reset", "POST", u(*st), 0.2)
    time.sleep(1.5)

    # Root page
    code, body = R.req("GET", "/")
    digest = "sha256=" + hashlib.sha256(body).hexdigest()
    R.write(
        {
            "step": "root",
            "method": "GET",
            "url": "/",
            "code": code,
            "len": len(body),
            "body": digest,
        }
    )

    # GET every entity, plain and detail=all
    for d, names in E.items():
        for n in names:
            R.rec("get", "GET", u(d, n))
            R.rec("get detail", "GET", u(d, n, q="detail=all"))
            R.rec("get detail=state", "GET", u(d, n, q="detail=state"))

    # Error cases
    for m, url in [
        ("GET", "/nodomain/x"),
        ("GET", "/switch/Nope"),
        ("POST", "/switch/Nope/turn_on"),
        ("GET", "/switch"),
        ("GET", "/switch/"),
        ("POST", "/nodomain/x/set"),
        ("POST", u("sensor", "Temp Sensor")),
        ("POST", u("sensor", "Temp Sensor", "set")),
        ("POST", u("binary_sensor", "Door Sensor", "set")),
        ("POST", u("text_sensor", "Plain Text Sensor", "set")),
        ("POST", u("event", "Doorbell")),
        ("POST", u("event", "Doorbell", "trigger")),
        ("GET", u("sensor", "Temp Sensor", "foo")),
        ("GET", u("event", "Doorbell", "foo")),
        ("POST", u("switch", "Relay")),
        ("POST", u("switch", "Relay", "bogus")),
        ("POST", u("button", "Bump")),
        ("POST", u("button", "Bump", "bogus")),
        ("POST", u("number", "Level", "bogus", "value=3")),
        ("POST", u("light", "RGBWW Light", "bogus")),
        ("POST", u("fan", "Fan One", "bogus")),
        ("POST", u("cover", "Blind", "bogus")),
        ("POST", u("lock", "Front Lock", "bogus")),
        ("POST", u("climate", "Thermo", "bogus")),
        ("POST", u("alarm_control_panel", "Alarm", "bogus")),
        ("POST", u("water_heater", "Boiler", "bogus")),
        ("POST", u("valve", "Water Valve", "bogus")),
        ("POST", u("select", "Mode Select", "bogus")),
        ("POST", u("text", "Note", "bogus")),
        ("POST", u("date", "Day", "bogus")),
        ("PUT", u("switch", "Relay", "turn_on")),
        ("DELETE", u("switch", "Relay")),
        ("GET", "/switch/relay"),
        ("GET", "/switch/Relay%20"),
    ]:
        R.rec("err", m, url, 0.3)
    if not a.no_update:
        R.rec("err", "POST", u("update", "Firmware", "bogus"))
    R.state("after errors", "switch", "Relay")

    sse = Sse(a.host) if a.sse_out else None
    if sse:
        sse.start()
        time.sleep(4)

    # GET with an action segment (dev: match_url sets no action for GET)
    R.act("switch", "Relay", "toggle", method="GET")
    R.act("button", "Bump", "press", method="GET", extra=[("number", "Level")])
    R.act("light", "RGBWW Light", "turn_on", method="GET")

    # switch
    for ac in [
        "turn_on",
        "turn_off",
        "toggle",
        "toggle",
        "turn_on",
        "turn_on",
        "turn_off",
    ]:
        R.act("switch", "Relay", ac)
    # button
    R.act("button", "Bump", "press", extra=[("number", "Level")])
    # lock
    for ac in ["unlock", "lock", "open", "lock", "unlock"]:
        R.act("lock", "Front Lock", ac)
    # light RGBWW
    L = "RGBWW Light"
    dbg = [("text_sensor", "RGBWW dbg")]
    for q, w in [
        ("brightness=128&r=255&g=128&b=0", 0.6),
        ("color_temp=250", 0.6),
        ("brightness=1", 0.6),
        ("brightness=127.5", 0.6),
        ("brightness=300", 0.6),
        ("brightness=abc", 0.6),
        ("r=1&g=2&b=3", 0.6),
        ("r=254.9&g=0.4&b=100", 0.6),
        ("color_temp=153", 0.6),
        ("color_temp=500.5", 0.6),
        ("brightness=255&transition=2", 2.6),
        ("brightness=10&transition=1.5", 2.6),
        ("effect=Pulse", 0.6),
        ("effect=Strobe", 0.6),
        ("effect=None", 0.6),
        ("effect=bogus", 0.6),
        ("flash=1&r=0&g=0&b=255", 1.6),
        ("white_value=200", 0.6),
    ]:
        R.act("light", L, "turn_on", q, wait=w, extra=dbg)
    R.act("light", L, "turn_off", "transition=1", wait=1.6, extra=dbg)
    R.act("light", L, "toggle", wait=0.6, extra=dbg)
    R.act("light", L, "turn_off", "brightness=50", wait=0.6, extra=dbg)
    R.act("light", L, "turn_on", "flash=0&transition=0", wait=0.6, extra=dbg)
    R.act("light", L, "turn_off", wait=0.6, extra=dbg)
    # light RGBW
    L = "RGBW Light"
    dbg = [("text_sensor", "RGBW dbg")]
    for q in [
        "r=10&g=20&b=30&white_value=200&brightness=77",
        "white_value=0",
        "white_value=255&r=0&g=0&b=0",
        "white_value=33.3",
    ]:
        R.act("light", L, "turn_on", q, wait=0.6, extra=dbg)
    R.act("light", L, "turn_off", wait=0.6, extra=dbg)
    # fan
    for ac, q in steps(
        """
        turn_on turn_on:speed_level=3 turn_on:oscillation=true turn_on:oscillation=on
        turn_on:oscillation=toggle turn_on:oscillation=bogus turn_on:speed_level=9 turn_on:speed_level=0
        turn_on:direction=reverse&preset_mode=Eco turn_off:speed_level=2 toggle turn_off:oscillation=false
        """
    ):
        R.act("fan", "Fan One", ac, q)
    # cover
    for ac, q in steps(
        """
        open close stop set:position=0.5 set:tilt=0.3 set:position=0.25&tilt=0.75 toggle stop_tilt set
        set:position=abc open:position=0.1
        """
    ):
        R.act("cover", "Blind", ac, q)
    # valve
    for ac, q in steps("open close set:position=0.4 stop toggle set"):
        R.act("valve", "Water Valve", ac, q)
    # number / select / text
    for q in ["value=42.5", "value=abc", "value=1000", None, "value=0.25", "value=-1"]:
        R.act("number", "Level", "set", q)
    for q in ["option=two", "option=three%20four", "option=bogus", None]:
        R.act("select", "Mode Select", "set", q)
    for q in ["value=hello%20world", "value=", None, "value=%C3%A9t%C3%A9"]:
        R.act("text", "Note", "set", q)
    # date / time / datetime
    for d, n, vals in [
        (
            "date",
            "Day",
            ["value=2026-11-29", "value=", None, "value=garbage", "value=2026-02-30"],
        ),
        (
            "time",
            "Clock",
            ["value=01:02:03", "value=", None, "value=25:61:00", "value=7:5"],
        ),
        (
            "datetime",
            "Moment",
            ["value=2026-11-29%2001:02:03", "value=", None, "value=nope"],
        ),
    ]:
        for q in vals:
            R.act(d, n, "set", q)
    # climate
    for ac, q in steps(
        """
        set:mode=COOL set:target_temperature=23.5 set:fan_mode=HIGH set:swing_mode=VERTICAL set:preset=ECO
        set:mode=BOGUS set:target_temperature=abc set:mode=OFF set
        """
    ):
        R.act("climate", "Thermo", ac, q)
    for ac, q in steps(
        """
        set:target_temperature_low=18&target_temperature_high=25 set:target_temperature_low=abc
        set:mode=OFF set:mode=HEAT_COOL&target_temperature_high=26
        """
    ):
        R.act("climate", "Thermo2", ac, q)
    # alarm
    for ac, q in steps(
        """
        arm_away:code=1234 disarm:code=0000 disarm:code=1234 arm_home:code=1234 disarm:code=1234 arm_night:code=1234
        disarm disarm:code=1234 arm_vacation:code=1234 disarm:code=1234
        """
    ):
        R.act("alarm_control_panel", "Alarm", ac, q)
    # water heater
    for ac, q in steps(
        """
        set:mode=ECO set:target_temperature=55.5 set:away=true set:is_on=false set:mode=bogus set:away=maybe
        set set:is_on=true&away=false&mode=PERFORMANCE
        """
    ):
        R.act("water_heater", "Boiler", ac, q)
    # update
    if not a.no_update:
        R.act("update", "Firmware", "install", wait=1.0)

    # Event: GET before any event fired is in the GET phase; fire ring then knock and read back
    for b in ["Ring", "Knock"]:
        R.rec("fire " + b, "POST", u("button", b, "press"), 0.6)
        R.rec("after " + b, "GET", u("event", "Doorbell"))
        R.rec("after " + b, "GET", u("event", "Doorbell", q="detail=all"))
        R.rec("after " + b, "GET", u("event", "Doorbell", q="detail=state"))

    if sse:
        time.sleep(1)
        sse.stop = True
        sse.join(5)
        if sse.error or sse.is_alive() or not (events := sse.parse()):
            print(f"SSE capture failed: {sse.error or 'no events'}")
            pathlib.Path(a.sse_out).unlink(missing_ok=True)
            return 1
        with pathlib.Path(a.sse_out).open("w", encoding="utf-8") as f:
            for ev, data in events:
                if ev == "log":
                    f.write("log " + mask_log(data) + "\n")
                elif ev == "state":
                    f.write("state " + data + "\n")
                elif ev == "ping":
                    f.write(
                        "ping " + re.sub(r'"uptime":\d+', '"uptime":N', data) + "\n"
                    )
                else:
                    f.write(f"{ev} {data}\n")

    # /events listing: state events carrying "domain" are the detail=all listing
    s2 = Sse(a.host)
    s2.start()
    time.sleep(8)
    s2.stop = True
    s2.join(5)
    listing = sorted(
        {
            json.loads(d).get("id", "?")
            for ev, d in s2.parse()
            if ev == "state" and d.startswith("{") and '"domain"' in d
        }
    )
    if s2.error or s2.is_alive() or not listing:
        print(f"SSE listing failed: {s2.error or 'empty'}")
        return 1
    R.write({"step": "events listing", "count": len(listing), "ids": listing})
    # a row that differs when the two runs dropped different numbers of requests
    R.write({"step": "summary", "fail": R.fail})
    print(f"done fail={R.fail} retries={R.retries} listing={len(listing)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
