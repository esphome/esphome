"""online_image non-blocking request driver (#23629): an image server with delays and validators, plus API flows.

oidrive.py DEVICE HOST_IP LABEL FLOW [MINUTES]   FLOW: func | per | heap1 | heap3 | soak
Serves WWW (env, default www/ next to this file, from mkimg.py) on HOST_IP:8765. Path tokens before the file name:
h<ms> delays the headers, b<ms> spreads the body over that time, rnd picks both at random; every file has its own
ETag and Last-Modified and gets a 304 when the request sends them back. API_KEY env = Noise key (unset: plaintext).
Writes LABEL-FLOW.txt (results), LABEL-FLOW-req.txt (server requests) and LABEL-FLOW-devlog.txt in the current
directory.
"""

import asyncio
import email.utils
import json
import os
from pathlib import Path
import random
import re
import signal
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from apiconn import connect, log_text  # noqa: E402

HOST, SERVER, LABEL, FLOW = sys.argv[1:5]
MINUTES = float(sys.argv[5]) if len(sys.argv) > 5 else 10
WWW = Path(os.environ.get("WWW", Path(__file__).parent / "www"))
COLORS = {k: tuple(v) for k, v in json.loads((WWW / "colors.json").read_text()).items()}
PORT = 8765
B = f"http://{SERVER}:{PORT}"
OUT = Path(f"{LABEL}-{FLOW}.txt").open("w", buffering=1, encoding="utf-8")  # noqa: SIM115
REQ = Path(f"{LABEL}-{FLOW}-req.txt").open("w", buffering=1, encoding="utf-8")  # noqa: SIM115
T0 = time.monotonic()
FAILS: list[str] = []
# longest loop gap a non-blocking case may show; 0 turns the check off (dev blocks on the header wait by design)
GAP_LIMIT_MS = int(os.environ.get("GAP_LIMIT_MS", "100"))
# free heap the last heap round may lose against round 1
HEAP_TOL = int(os.environ.get("HEAP_TOL", "2048"))


def now() -> float:
    return time.monotonic() - T0


def say(msg: str) -> None:
    if msg.startswith("FAIL"):
        FAILS.append(msg)
    line = f"{now():8.2f} {msg}"
    print(line, flush=True)
    OUT.write(line + "\n")


def q565(c: tuple[int, int, int]) -> tuple[int, int, int]:
    return (c[0] >> 3, c[1] >> 2, c[2] >> 3)


def file_for_px(px: str) -> str:
    c = (int(px[0:2], 16), int(px[2:4], 16), int(px[4:6], 16))
    hits = [f for f, col in COLORS.items() if q565(col) == q565(c)]
    return hits[0] if hits else f"?{px}"


def etag(f: str) -> str:
    return f'"{f}-v1"'


def lastmod(f: str) -> str:
    n = sorted(COLORS).index(f) if f in COLORS else 99
    return email.utils.formatdate(1700000000 + n * 86400, usegmt=True)


requests: list[dict] = []
rnd = random.Random(23629)


async def handle(r: asyncio.StreamReader, w: asyncio.StreamWriter) -> None:
    rec = {"t": now(), "path": "?", "code": 0, "state": "open"}
    requests.append(rec)
    try:
        async with asyncio.timeout(10):
            line = await r.readuntil(b"\r\n")
            hdr = await r.readuntil(b"\r\n\r\n")
        path = line.split(b" ")[1].decode()
        hd = {}
        for h in hdr.decode(errors="replace").split("\r\n"):
            k, _, v = h.partition(":")
            if k:
                hd[k.strip().lower()] = v.strip()
        segs = path.split("?")[0].strip("/").split("/")
        f, toks = segs[-1], segs[:-1]
        hdelay = body = 0
        for t in toks:
            if re.fullmatch(r"h\d+", t):
                hdelay = int(t[1:])
            elif re.fullmatch(r"b\d+", t):
                body = int(t[1:])
            elif t == "rnd":
                hdelay = rnd.randint(0, 1500)
                body = rnd.randint(500, 2000) if rnd.random() < 0.3 else 0
        inm, ims = hd.get("if-none-match", ""), hd.get("if-modified-since", "")
        rec.update(path=path, file=f, inm=inm, ims=ims, h=hdelay, b=body)
        if hdelay:
            await asyncio.sleep(hdelay / 1000)
        fp = WWW / f
        # a reader that stopped must end as a recorded error, not an open request
        async with asyncio.timeout(body / 1000 + 10):
            if f not in COLORS or not fp.is_file():
                w.write(
                    b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                )
                rec["code"] = 404
            elif (inm and inm == etag(f)) or (ims and ims == lastmod(f)):
                w.write(
                    (
                        f"HTTP/1.1 304 Not Modified\r\nETag: {etag(f)}\r\nLast-Modified: {lastmod(f)}"
                        "\r\nConnection: close\r\n\r\n"
                    ).encode()
                )
                rec["code"] = 304
            else:
                data = fp.read_bytes()
                w.write(
                    f"HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: {len(data)}\r\n"
                    f"ETag: {etag(f)}\r\nLast-Modified: {lastmod(f)}\r\nConnection: close\r\n\r\n".encode()
                )
                rec["code"] = 200
                if body:
                    n = 10
                    step = -(-len(data) // n)
                    for i in range(0, len(data), step):
                        w.write(data[i : i + step])
                        await w.drain()
                        await asyncio.sleep(body / 1000 / n)
                else:
                    w.write(data)
            await w.drain()
        rec["state"] = "sent"
    except (ConnectionError, TimeoutError, asyncio.IncompleteReadError) as exc:
        rec["state"] = f"err {type(exc).__name__}"
    except Exception as exc:  # noqa: BLE001
        rec["state"] = f"err {type(exc).__name__}"
        say(f"FAIL server: {rec['path']} raised {type(exc).__name__}: {exc}")
    finally:
        rec["end"] = now()
        REQ.write(json.dumps(rec) + "\n")
        w.close()


class Dev:
    def __init__(self) -> None:
        self.lines: list[tuple[float, str]] = []
        self.cli = None
        self.svc: dict = {}

    def on_log(self, msg) -> None:
        txt = log_text(msg)
        self.lines.append((now(), txt))

    async def open(self) -> None:
        self.cli = await connect(HOST, tries=90)
        _, svcs = await self.cli.list_entities_services()
        self.svc = {s.name: s for s in svcs}
        from aioesphomeapi import LogLevel

        self.cli.subscribe_logs(self.on_log, log_level=LogLevel.LOG_LEVEL_DEBUG)

    async def call(self, name: str, **kw) -> None:
        await self.cli.execute_service(self.svc[name], kw)

    def mark(self) -> int:
        return len(self.lines)

    def since(self, m: int, pat: str) -> list[tuple[float, str, re.Match]]:
        rx = re.compile(pat)
        return [(t, s, mm) for t, s in self.lines[m:] if (mm := rx.search(s))]

    async def wait(self, m: int, pat: str, timeout: float, count: int = 1) -> list:
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            got = self.since(m, pat)
            if len(got) >= count:
                return got
            await asyncio.sleep(0.05)
        return self.since(m, pat)


D = Dev()
L = "abc"


def reqs_since(t: float) -> list[dict]:
    return [r for r in requests if r["t"] >= t]


def stuck_reqs(rs: list[dict]) -> list[str]:
    """Requests still open, or ones the server timed out on because the reader stopped."""
    return [
        f"{r['path']} {r['state']}"
        for r in rs
        if r["state"] in ("open", "err TimeoutError")
    ]


def leaks(rs: list[dict]) -> list[str]:
    out = []
    for r in rs:
        f = r.get("file", "")
        for v, own in ((r.get("inm"), etag(f)), (r.get("ims"), lastmod(f))):
            if v and v != own:
                out.append(f"{r['path']} sent {v}")
    return out


async def case(
    name: str,
    steps: list,
    img: int = 0,
    expect: str | None = None,
    settle: float = 20,
    quiet: float = 3,
    pre: float = 1.5,
    code: int | None = None,
    gap: bool = False,
) -> dict:
    """Run steps [(delay_before, which, url)], then wait until no request is open and the image is quiet.
    expect="error": ok when an OIE fired and nothing finished; any other case fails on an OIE.
    code: HTTP code the last request must get. A request that sends another file's validators fails the case, and
    so does one still open when settle ends or one the server timed out on, and any OIS/OIF/OIE of another image.
    gap: fail when the longest loop gap is over GAP_LIMIT_MS."""
    await asyncio.sleep(pre)
    m, t = D.mark(), now()
    for delay, which, url in steps:
        if delay:
            await asyncio.sleep(delay)
        if url is None:
            await D.call("upd", which=which)
        else:
            await D.call("seturl", which=which, url=url)
    end = time.monotonic() + settle
    last_n = -1
    stable_since = time.monotonic()
    while time.monotonic() < end:
        await asyncio.sleep(0.2)
        n = len(D.since(m, rf"OI[FE] {L[img]} ")) + len(reqs_since(t))
        busy = any(r["state"] == "open" for r in reqs_since(t))
        if n != last_n or busy:
            last_n, stable_since = n, time.monotonic()
        elif time.monotonic() - stable_since > quiet and n > 0:
            break
    fins = D.since(m, rf"OIF {L[img]} cached=(\d) px=(\w+) gap=(\d+)")
    errs = D.since(m, rf"OIE {L[img]} gap=(\d+)")
    gaps = [int(x[2].group(3)) for x in fins] + [int(x[2].group(1)) for x in errs]
    others = [x[1] for x in D.since(m, r"OI[SFE] ([abc])\b") if x[2].group(1) != L[img]]
    over = gap and GAP_LIMIT_MS > 0 and bool(gaps) and max(gaps) > GAP_LIMIT_MS
    rs = reqs_since(t)
    stuck = stuck_reqs(rs)
    shown = file_for_px(fins[-1][2].group(2)) if fins else "-"
    res = {
        "case": name,
        "requests": [
            f"{r['path'].split('/', 1)[-1]}:{r['code']}{'' if r['state'] == 'sent' else '/' + r['state']}"
            + (f" INM={r['inm']}" if r.get("inm") else "")
            + (" IMS" if r.get("ims") else "")
            for r in rs
        ],
        "finished": len(fins),
        "cached": sum(int(x[2].group(1)) for x in fins),
        "errors": len(errs),
        "err_after": [round(x[0] - t, 2) for x in errs],
        "fin_after": [round(x[0] - t, 2) for x in fins],
        "shown": shown,
        "expect": expect,
        "ok": (
            (bool(errs) and not fins)
            if expect == "error"
            else (expect is None or shown == expect) and not errs
        )
        and (code is None or bool(rs) and rs[-1]["code"] == code)
        and not leaks(rs)
        and not stuck
        and not others
        and not over,
        "stuck": stuck,
        "other_images": others,
        "gap_over_limit": over,
        "max_gap_ms": max(gaps) if gaps else None,
        "gaps": gaps,
        "already": len(D.since(m, r"Image already being updated")),
        "next": len(D.since(m, r"URL changed during an update")),
        "leaks": leaks(rs),
    }
    say(json.dumps(res))
    if not res["ok"]:
        FAILS.append(name)
    return res


def u(path: str) -> str:
    return f"{B}/{path}"


async def flow_func() -> None:
    for i in range(5):
        await case(
            f"headers 1.5 s late #{i + 1}",
            [(0, 0, u(f"h1500/c{i}.png"))],
            expect=f"c{i}.png",
            gap=True,
        )
    for i in range(3):
        await case(
            f"headers 6 s late (timeout 4.5 s) #{i + 1}",
            [(0, 0, u(f"h6000/c{5 + i}.png"))],
            expect="error",
            settle=15,
        )
    await case(
        "pending: switch once",
        [(0, 0, u("h1500/c8.png")), (0.3, 0, u("c9.png"))],
        expect="c9.png",
        gap=True,
    )
    await case(
        "pending: quick triple",
        [
            (0, 0, u("h1500/c10.png")),
            (0.2, 0, u("h1500/c11.png")),
            (0.2, 0, u("c12.png")),
        ],
        expect="c12.png",
        gap=True,
    )
    # during the download: wait for the download to start (headers fast, body spread over 2 s)
    for label, seq, exp in (
        ("download: switch once", ["b2000/c13.png", "c14.png"], "c14.png"),
        (
            "download: quick triple",
            ["b2000/c15.png", "b2000/c16.png", "c17.png"],
            "c17.png",
        ),
    ):
        await asyncio.sleep(1.5)
        m = D.mark()
        await D.call("seturl", which=0, url=u(seq[0]))
        if not await D.wait(m, r"OIS a", 5):
            say(f"FAIL {label}: download of {seq[0]} did not start")
        await asyncio.sleep(0.3)
        await case(
            label + " (first URL sent before)",
            [(0.2 if i else 0, 0, u(p)) for i, p in enumerate(seq[1:])],
            expect=exp,
            pre=0,
            gap=True,
        )
    # validators: switch mid-download, then update() the new URL twice
    await asyncio.sleep(1.5)
    m = D.mark()
    await D.call("seturl", which=0, url=u("b2000/c18.png"))
    if not await D.wait(m, r"OIS a", 5):
        say("FAIL validators: download of c18 did not start")
    await asyncio.sleep(0.3)
    await case(
        "validators: switch mid-download to c19",
        [(0, 0, u("c19.png"))],
        expect="c19.png",
        pre=0,
    )
    await case(
        "validators: update() c19 (expect its own ETag, 304)",
        [(0, 0, None)],
        expect="c19.png",
        code=304,
    )
    await case(
        "validators: update() c19 again",
        [(0, 0, None)],
        expect="c19.png",
        code=304,
    )
    await case(
        "validators: set_url c18 (fresh, no validators)",
        [(0, 0, u("c18.png"))],
        expect="c18.png",
    )
    await case(
        "validators: update() c18 (304)", [(0, 0, None)], expect="c18.png", code=304
    )
    # back to the in-progress URL while pending
    await case(
        "pending: set A, B, back to A",
        [
            (0, 0, u("h1500/c20.png")),
            (0.2, 0, u("c21.png")),
            (0.2, 0, u("h1500/c20.png")),
        ],
        expect="c20.png",
        gap=True,
    )
    await case(
        "download: set A, B, back to A",
        [
            (0, 0, u("b2000/c22.png")),
            (0.5, 0, u("c23.png")),
            (0.2, 0, u("b2000/c22.png")),
        ],
        expect="c22.png",
        gap=True,
    )
    # errors
    await case("404", [(0, 0, u("nope.png"))], expect="error", settle=10)
    await case(
        "refused port",
        [(0, 0, f"http://{SERVER}:8799/c1.png")],
        expect="error",
        settle=10,
    )
    await case(
        "unreachable address",
        [(0, 0, "http://192.0.2.1:8765/c1.png")],
        expect="error",
        settle=25,
        quiet=8,
    )
    # two images at once
    await asyncio.sleep(1.5)
    m, t = D.mark(), now()
    await D.call("seturl", which=0, url=u("b1000/c24.png"))
    await D.call("seturl", which=1, url=u("b1000/c25.png"))
    fa = await D.wait(m, r"OI[FE] a .*", 15)
    fb = await D.wait(m, r"OI[FE] b .*", 15)
    sa, sb = (
        file_for_px(g.group(1))
        if f and (g := re.search(r"px=(\w+)", f[-1][1]))
        else "-"
        for f in (fa, fb)
    )
    say(
        ("" if (sa, sb) == ("c24.png", "c25.png") else "FAIL ")
        + "two images: a="
        + "; ".join(x[1][-60:] for x in fa)
        + " | b="
        + "; ".join(x[1][-60:] for x in fb)
        + f" | a shown {sa} b shown {sb} requests {len(reqs_since(t))}"
    )


async def flow_periodic() -> None:
    # periodic 5 s on image c for 30 s
    await asyncio.sleep(1.5)
    m, t = D.mark(), now()
    await D.call("seturl", which=2, url=u("c26.png"))
    if not await D.wait(m, r"OI[FE] c", 10):
        say("FAIL periodic: first c26 fetch never ended")
    mp = D.mark()
    await D.call("periodic", enable=True)
    await asyncio.sleep(31)
    await D.call("periodic", enable=False)
    await asyncio.sleep(4)
    rs = reqs_since(t)
    # 31 s of 5 s polling gives about 6 finishes; count only those after the enable, so the manual fetch is not one
    bad = len(D.since(mp, r"OIF c")) < 4 or D.since(m, r"OIE c")
    say(
        ("FAIL " if bad else "")
        + f"periodic 30 s: requests {len(rs)} codes {[r['code'] for r in rs]} finished {len(D.since(m, r'OIF c'))} "
        f"cached {len(D.since(m, r'OIF c cached=1'))} errors {len(D.since(m, r'OIE c'))} "
        f"gaps {[int(x[2].group(1)) for x in D.since(m, r'OI[FE] c.*gap=(\d+)')]}"
    )


def longurl(n_total: int, f: str) -> str:
    pad = n_total - len(B) - 2 - len(f)
    return f"{B}/{'x' * pad}/{f}"


async def heap_after(m: int) -> tuple[str, tuple[int, int] | None]:
    """The first HEAP line after mark m as text, and its (free, big)."""
    got = await D.wait(m, r"HEAP free=(\d+) big=(\d+) min=(\d+)", 8)
    if not got:
        return "-", None
    g = got[0][2]
    return got[0][1].split("HEAP ")[1], (int(g.group(1)), int(g.group(2)))


async def flow_heap(imgs: int, length: int) -> None:
    await asyncio.sleep(10)
    m = D.mark()
    text, before = await heap_after(m)
    say(f"{'' if before else 'FAIL '}before: {text}")
    first = last = None
    for rnd_ in range(4):
        m = D.mark()
        for i in range(imgs):
            url = longurl(length, f"c{20 + i}.png")
            if rnd_ == 0 and i == 0:
                say(f"url length {len(url)}")
            await D.call("seturl", which=i, url=url)
        # each image needs its own finish: two on one image must not stand in for another
        end = time.monotonic() + 20
        ended = 0
        for i in range(imgs):
            ended += bool(
                await D.wait(m, rf"OIF {L[i]} ", max(0.0, end - time.monotonic()))
            )
        await asyncio.sleep(4)
        errs = D.since(m, r"OIE ")
        heap, last = await heap_after(D.mark())
        first = first or last
        bad = ended < imgs or errs or heap == "-"
        say(
            f"{'FAIL ' if bad else ''}round {rnd_ + 1}: ended {ended}/{imgs} errors {len(errs)} heap {heap}"
        )
    # rounds 2 to 4 set the same URLs again, so free heap should stay flat after round 1
    if first and last:
        drop = first[0] - last[0]
        say(
            f"{'FAIL ' if drop > HEAP_TOL else ''}heap round 1 to 4: free {-drop:+d} (tolerance {HEAP_TOL}), "
            f"largest block {first[1]} -> {last[1]}"
        )


def count_foreign_errors(events: list[tuple[str, str]]) -> int:
    """Count ("E", _) events whose fetch was not big.png, given ("SET", url) and ("F"/"E", _) events in order.
    Models set_url() + update(): a set to a different URL marks it changed until the next request starts (even if a
    later set returns to the URL in flight); a set during a fetch queues the URL set last when it is marked changed."""
    url = inflight = None
    changed = pending = False
    bad = 0
    for kind, val in events:
        if kind == "SET":
            changed |= val != url
            url = val
            if inflight is None:
                inflight, changed = url, False
            else:
                pending = changed
            continue
        if kind == "E" and not (inflight or "").endswith("/big.png"):
            bad += 1
        inflight = None
        if pending:
            inflight, changed, pending = url, False, False
    return bad


def soak_errors(m0: int, i: int, n: str) -> int:
    """OIE lines of image n whose fetch was not big.png (known not to fit)."""
    return count_foreign_errors(
        [
            ("SET", mm.group(1)) if mm.group(1) else (mm.group(2), "")
            for *_, mm in D.since(m0, rf"OISET {i} (\S+)|OI([FE]) {n} ")
        ]
    )


async def flow_soak() -> None:
    m0, t0 = D.mark(), now()
    files = [f for f in COLORS if f != "big.png"]
    last = {0: None, 1: None}
    switches = {0: 0, 1: 0}
    end = time.monotonic() + MINUTES * 60
    while time.monotonic() < end:
        which = rnd.randint(0, 1)
        f = "big.png" if rnd.random() < 0.1 else rnd.choice(files)
        url = u(f"rnd/i{which}/{f}")
        await D.call("seturl", which=which, url=url)
        last[which], switches[which] = f, switches[which] + 1
        await asyncio.sleep(rnd.uniform(0.05, 2.5))
    # end on a small file per image, so a last draw of big.png (known not to fit) cannot decide the result
    m = D.mark()
    for i in range(2):
        last[i], switches[i] = files[i], switches[i] + 1
        await D.call("seturl", which=i, url=u(f"rnd/i{i}/{files[i]}"))
    end = time.monotonic() + 30
    while time.monotonic() < end and any(
        not (fs := D.since(m, rf"OIF {n} cached=\d px=(\w+)"))
        or file_for_px(fs[-1][2].group(1)) != files[i]
        for i, n in enumerate("ab")
    ):
        await asyncio.sleep(0.5)
    await asyncio.sleep(5)
    # give the server's own body timeout time to end any request still open
    end = time.monotonic() + 15
    while time.monotonic() < end and any(r["state"] == "open" for r in reqs_since(t0)):
        await asyncio.sleep(0.5)
    rs = reqs_since(t0)
    heaps = [int(x[2].group(1)) for x in D.since(m0, r"HEAP free=(\d+)")]
    bigs = [int(x[2].group(1)) for x in D.since(m0, r"HEAP free=\d+ big=(\d+)")]
    for i, n in enumerate("ab"):
        fins = D.since(m0, rf"OIF {n} cached=\d px=(\w+)")
        errs = D.since(m0, rf"OIE {n} ")
        # only a finish after the final switch counts; none at all is a mismatch
        final = D.since(m, rf"OIF {n} cached=\d px=(\w+)")
        shown = file_for_px(final[-1][2].group(1)) if final else "-"
        sets = D.since(m0, rf"OISET {i} ")
        say(
            f"soak image {n}: switches {switches[i]} (device saw {len(sets)}) requests "
            f"{sum(1 for r in rs if f'/i{i}/' in r['path'])} finished {len(fins)} errors {len(errs)} "
            f"last set {last[i]} shown {shown} {'OK' if shown == last[i] else 'MISMATCH'}"
        )
        if shown != last[i]:
            FAILS.append(f"soak image {n} mismatch")
        if foreign := soak_errors(m0, i, n):
            FAILS.append(f"soak image {n}: {foreign} errors not on big.png")
    if leaks(rs):
        FAILS.append(f"soak leaks {len(leaks(rs))}")
    if stuck := stuck_reqs(rs):
        FAILS.append(f"soak stuck requests {len(stuck)}")
    say(
        f"soak totals: requests {len(rs)} codes { {c: sum(1 for r in rs if r['code'] == c) for c in {r['code'] for r in rs}} } "
        f"aborted {sum(1 for r in rs if r['state'] != 'sent') - len(stuck)} stuck {stuck} "
        f"already-being-updated {len(D.since(m0, r'Image already being updated'))} "
        f"fetching-it-next {len(D.since(m0, r'URL changed during an update'))} "
        f"download-failed {len(D.since(m0, r'OIE '))} "
        f"leaks {len(leaks(rs))} "
        f"heap free {min(heaps) if heaps else '-'}..{max(heaps) if heaps else '-'} big {min(bigs) if bigs else '-'}..{max(bigs) if bigs else '-'}"
    )
    allgaps = [int(x[2].group(1)) for x in D.since(m0, r"OI[FE] \w .*gap=(\d+)")]
    say(
        f"soak gaps: max {max(allgaps) if allgaps else '-'} over {len(allgaps)} ends; >100 ms {sum(g > 100 for g in allgaps)}"
    )
    if GAP_LIMIT_MS and allgaps and max(allgaps) > GAP_LIMIT_MS:
        FAILS.append(f"soak gap {max(allgaps)} ms over {GAP_LIMIT_MS} ms")


async def flow_per() -> None:
    await asyncio.sleep(8)
    await flow_periodic()


FLOWS = {
    "func": flow_func,
    "heap1": lambda: flow_heap(1, 77),
    "heap3": lambda: flow_heap(3, 167),
    "per": flow_per,
    "soak": flow_soak,
}


async def main() -> None:
    if FLOW not in FLOWS:
        sys.exit(f"unknown flow {FLOW}")
    # run.sh's timeout sends SIGTERM; exit through the finally below so the device log is still written
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
    server = await asyncio.start_server(handle, "0.0.0.0", PORT)
    async with server:
        await D.open()
        say(f"connected {LABEL} {FLOW}")
        try:
            await FLOWS[FLOW]()
        finally:
            Path(f"{LABEL}-{FLOW}-devlog.txt").write_text(
                "".join(f"{t:8.2f} {s}\n" for t, s in D.lines), encoding="utf-8"
            )
        await D.cli.disconnect()
    if FAILS:
        say(f"FAILED {len(FAILS)}: {'; '.join(FAILS)}")
        sys.exit(1)


asyncio.run(main())
