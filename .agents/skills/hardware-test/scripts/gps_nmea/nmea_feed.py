"""Feed NMEA into an ESP's UART0 RX through its USB-serial bridge and capture the log on the same port.

  nmea_feed.py PORT OUT SCENARIO [--baud 115200] [--reset] [--quiet S] [--seconds S] [--replay-file F]

The device config is common.yaml: a `uart` with rx_pin GPIO3 next to the logger on UART0 at the same baud, so
the host writes sentences and reads log lines on one port. Every block sent is logged into OUT as `[feed] ...`, and the
expected values of each fix epoch as `[exp] key=value ...` (exact decimals), so an analysis can match the device's
`D` lines (internal values), `S` lines (sensor states), `T` lines (system clock) and `L` lines (load counters).

Scenarios (made-up tracks, no real places implied):
  values  multi-talker fix epochs (GN/GP/GB/GL/GA RMC+GGA, plus GSA/GSV/VTG/GLL noise), S/W, N/E and S/E legs,
          5 and 7 minute decimals, 3-digit longitude, negative altitude; 1 Hz
  nofix   receiver-clock no-fix sentences (RMC V, GGA quality 0, date 2025-12-02), then no-fix with a stale
          position, then a fix on 2026-03-15; checks NaN at boot, clock and position from no-fix data
  bad     bad lines between good epochs; each bad line carries marker values (alt >= 7000 m, sats >= 50,
          speed >= 700 kn) so an accepted bad line shows up in the device log
  time    fix epochs across 2028-02-28 -> 02-29 midnight (leap year), then a jump to 2026-12-31 23:59:52 across the
          year end; real-time 1 Hz
  load    10 Hz full epochs; altitude rises 1 cm per epoch so the device can count missed epochs
  bad2    edge cases for stricter field checks (status, time fraction, impossible dates, text after the checksum,
          partial location, fractional integers)
  ms      time fractions for GPSData::millisecond (none, .0, .5, .25, .123, .1234567 ...), malformed fractions with
          markers, then 40 epochs at 10 Hz with 100 ms steps
  geoid   GGA field 11: empty, values, no-fix GGA with a value, empty after values, malformed values with markers
  age     fixes, then no-fix GGA only (no position), then fixes again; for GPS::get_age()
  replay  a raw recording from a real receiver (--replay-file, default sim7670g-nofix-sample.nmea next to this
          script), one epoch per GLL line at 1 Hz, then fix epochs. A SIM7670G with no fix (AT+CGNSSPWR=1, AT+CGNSSTST=1, AT+CGNSSPORTSWITCH=0,0; NMEA on its USB port that
          ends in 19) sends RMC V with date 060180 and GGA quality 0: TinyGPS++ reads that date as 2080-01-06.
"""

from __future__ import annotations

import argparse
import datetime as dt
from decimal import Decimal
from pathlib import Path
import random
import re
import threading
import time


def utc(*args: int) -> dt.datetime:
    """NMEA times are UTC."""
    return dt.datetime(*args, tzinfo=dt.UTC)


TALKERS = ["GN", "GP", "GN", "GB", "GN", "GL", "GN", "GA"]


def cks(body: str) -> str:
    x = 0
    for c in body.encode("latin-1"):
        x ^= c
    return f"{x:02X}"


def sent(body: str, ending: str = "\r\n") -> bytes:
    """body without $ and *hh."""
    return f"${body}*{cks(body)}{ending}".encode("latin-1")


class Coord:
    """A coordinate held as integer minutes * 10^dec so the exact decimal is known."""

    def __init__(self, deg: int, minutes_units: int, dec: int, neg: bool, width: int):
        self.deg, self.units, self.dec, self.neg, self.width = (
            deg,
            minutes_units,
            dec,
            neg,
            width,
        )

    def step(self, d: int) -> None:
        self.units += d
        full = 60 * 10**self.dec
        while self.units >= full:
            self.units -= full
            self.deg += 1
        while self.units < 0:
            self.units += full
            self.deg -= 1

    def text(self) -> str:
        whole, frac = divmod(self.units, 10**self.dec)
        return f"{self.deg:0{self.width}d}{whole:02d}.{frac:0{self.dec}d}"

    def exact(self) -> Decimal:
        v = Decimal(self.deg) + Decimal(self.units) / (Decimal(10**self.dec) * 60)
        return -v if self.neg else v


class Track:
    def __init__(self, lat: Coord, lon: Coord, alt_cm: int, spd_e3: int, crs_e2: int):
        self.lat, self.lon, self.alt_cm, self.spd_e3, self.crs_e2 = (
            lat,
            lon,
            alt_cm,
            spd_e3,
            crs_e2,
        )
        self.sats, self.hdop_e2 = 9, 87

    def advance(self, i: int, alt_step: int = 7) -> None:
        self.lat.step(37 * 10 ** (self.lat.dec - 5) + i % 3)
        self.lon.step(-53 * 10 ** (self.lon.dec - 5) - i % 5)
        self.alt_cm += alt_step
        self.spd_e3 = 12345 + (i * 1111) % 20000
        self.crs_e2 = (23745 + i * 1234) % 36000
        self.sats = 6 + i % 9
        self.hdop_e2 = 55 + (i * 13) % 200


def fmt_alt(cm: int) -> str:
    s = "-" if cm < 0 else ""
    return f"{s}{abs(cm) // 100}.{abs(cm) % 100:02d}"


def hemis(c: Coord, pos: str, neg: str) -> str:
    return neg if c.neg else pos


def epoch(
    tr: Track,
    t: dt.datetime,
    talker: str = "GN",
    fix: bool = True,
    full: bool = True,
    stale_pos: bool = False,
    ending: str = "\r\n",
) -> tuple[bytes, dict]:
    hms = t.strftime("%H%M%S") + ".00"
    dmy = t.strftime("%d%m%y")
    lat, lon = tr.lat, tr.lon
    pos = f"{lat.text()},{hemis(lat, 'N', 'S')},{lon.text()},{hemis(lon, 'E', 'W')}"
    if not fix and not stale_pos:
        pos = ",,,"
    kn = f"{tr.spd_e3 // 1000}.{tr.spd_e3 % 1000:03d}"
    crs = f"{tr.crs_e2 // 100}.{tr.crs_e2 % 100:02d}"
    kmh = f"{tr.spd_e3 * 1.852 / 1000:.3f}"
    hdop = f"{tr.hdop_e2 // 100}.{tr.hdop_e2 % 100:02d}"
    out = b""
    status = "A" if fix else "V"
    mode = "A" if fix else "N"
    if fix:
        out += sent(
            f"{talker}RMC,{hms},{status},{pos},{kn},{crs},{dmy},,,{mode},V", ending
        )
    else:
        out += sent(f"{talker}RMC,{hms},{status},{pos},,,{dmy},,,{mode},V", ending)
    if full:
        out += sent(
            f"{talker}VTG,{crs},T,,M,{kn},N,{kmh},K,{mode}"
            if fix
            else f"{talker}VTG,,T,,M,,N,,K,N",
            ending,
        )
    q = "1" if fix else "0"
    out += sent(
        f"{talker}GGA,{hms},{pos},{q},{tr.sats:02d},{hdop},{fmt_alt(tr.alt_cm) if fix or stale_pos else ''},"
        f"M,{'-21.3' if fix else ''},M,,",
        ending,
    )
    if full:
        prns = ",".join(
            f"{p:02d}"
            for p in (2, 5, 12, 15, 18, 24, 25, 29)[: max(tr.sats - 1, 0) % 8 + 1]
        )
        out += sent(f"GNGSA,A,{3 if fix else 1},{prns},,,,,1.45,{hdop},1.10,1", ending)
        out += sent("GNGSA,A,3,71,72,85,,,,,,,,,,1.45,0.87,1.10,2", ending)
        out += sent(
            "GPGSV,3,1,11,02,48,047,38,05,15,298,27,12,71,192,44,15,08,322,22,1", ending
        )
        out += sent(
            "GPGSV,3,2,11,18,33,118,40,24,52,080,43,25,25,214,35,29,09,262,,1", ending
        )
        out += sent("GLGSV,1,1,03,71,40,021,35,72,62,277,41,85,12,140,,1", ending)
        out += sent("GBGSV,1,1,02,19,55,311,39,20,22,099,31,1", ending)
        out += sent(f"{talker}GLL,{pos},{hms},{status},{mode}", ending)
    exp = {
        "t": t.strftime("%H%M%S"),
        "d": dmy,
        "talker": talker,
        "fix": int(fix),
        "lat": str(lat.exact()),
        "lon": str(lon.exact()),
        "alt": fmt_alt(tr.alt_cm),
        "kn": kn,
        "crs": crs,
        "sat": tr.sats,
        "hdop": hdop,
    }
    return out, exp


# ---------------------------------------------------------------- scenarios -----------------------------------------
# Each scenario yields (delay_before_s, label, bytes, expected-or-None)


def sc_values():
    t = utc(2026, 3, 15, 12, 0, 0)
    legs = [
        (
            Track(
                Coord(41, 740741, 5, True, 2),
                Coord(71, 4592593, 5, True, 3),
                81234,
                0,
                0,
            ),
            20,
        ),
        (
            Track(
                Coord(7, 81234567, 7, False, 2),
                Coord(151, 77654321, 7, False, 3),
                1234,
                0,
                0,
            ),
            12,
        ),
        (
            Track(
                Coord(33, 1234567, 7, True, 2),
                Coord(18, 5432100, 7, False, 3),
                -1234,
                0,
                0,
            ),
            10,
        ),
    ]
    i = 0
    for tr, n in legs:
        for _ in range(n):
            tr.advance(i)
            talker = TALKERS[i % len(TALKERS)]
            data, exp = epoch(tr, t, talker)
            yield 1.0, f"values {i} {talker}", data, exp
            t += dt.timedelta(seconds=1)
            i += 1


def sc_nofix():
    tr = Track(
        Coord(41, 740741, 5, True, 2), Coord(71, 4592593, 5, True, 3), 81234, 0, 0
    )
    t = utc(2025, 12, 2, 10, 0, 0)  # receiver clock
    for i in range(15):
        tr.sats, tr.hdop_e2 = i % 4, 9999 - i
        data, exp = epoch(tr, t, "GN", fix=False)
        yield 1.0, f"nofix-empty {i}", data, exp
        t += dt.timedelta(seconds=1)
    stale = Track(Coord(10, 0, 5, False, 2), Coord(20, 0, 5, False, 3), 600000, 0, 0)
    for i in range(10):
        stale.sats, stale.hdop_e2 = 2, 2500 + i
        data, exp = epoch(stale, t, "GP", fix=False, stale_pos=True)
        yield 1.0, f"nofix-stale {i}", data, exp
        t += dt.timedelta(seconds=1)
    t = utc(2026, 3, 15, 12, 0, 0)
    for i in range(15):
        tr.advance(i)
        data, exp = epoch(tr, t, "GN")
        yield 1.0, f"fix {i}", data, exp
        t += dt.timedelta(seconds=1)


def good_after(tr, t, i):
    tr.advance(i)
    return epoch(tr, t, "GN")


def bad_cases(t: dt.datetime):
    """(name, bytes) with marker values: alt 7000+k m, sats 50+k, speed 700+k kn, lat 66 deg."""
    hms = t.strftime("%H%M%S") + ".00"
    dmy = t.strftime("%d%m%y")
    pos = "6612.34567,S,07145.67890,W"
    cases = []

    def gga(k, pos=pos, q="1", extra=""):
        return f"GNGGA,{hms},{pos},{q},{50 + k:02d},7.{k:02d},{7000 + k}.0,M,-21.3,M,,{extra}"

    def rmc(k, pos=pos, st="A", crs="45.00", date=dmy, hmsv=hms):
        return f"GNRMC,{hmsv},{st},{pos},{700 + k}.000,{crs},{date},,,A,V"

    k = 0

    def add(name, data):
        nonlocal k
        cases.append((k, name, data))
        k += 1

    b = gga(k)
    add("GGA wrong checksum", f"${b}*{int(cks(b), 16) ^ 1:02X}\r\n".encode())
    b = rmc(k)
    add("RMC wrong checksum", f"${b}*{int(cks(b), 16) ^ 0x10:02X}\r\n".encode())
    add("GGA no checksum", f"${gga(k)}\r\n".encode())
    add("RMC no checksum", f"${rmc(k)}\r\n".encode())
    add("GGA truncated mid-field, no checksum", f"${gga(k)[:40]}\r\n".encode())
    add(
        "GGA truncated, valid checksum (no lon)",
        sent(f"GNGGA,{hms},6612.34567,S,,,1,{50 + k:02d},7.00,{7000 + k}.0,M"),
    )
    add("GGA checksum one hex digit", (f"${gga(k)}*{cks(gga(k))[0]}\r\n").encode())
    add("GGA 110 chars, valid checksum", sent(gga(k, extra="0000," * 7)))
    add("RMC 110 chars, valid checksum", sent(rmc(k) + ",0000" * 10))
    add(
        "300 bytes without line end, then CRLF",
        bytes(random.Random(1).randrange(32, 127) for _ in range(300)) + b"\r\n",
    )
    add("lat minutes 60", sent(gga(k, pos="6660.00000,S,07145.67890,W")))
    add("lat 91 deg", sent(gga(k, pos="9100.00000,S,07145.67890,W")))
    add("lon 181 deg", sent(gga(k, pos="6612.34567,S,18100.00000,W")))
    add("hemisphere X", sent(gga(k, pos="6612.34567,X,07145.67890,W")))
    add("lat letters", sent(gga(k, pos="66a2.34567,S,07145.67890,W")))
    add("sats not a number", sent(gga(k).replace(f",{50 + k:02d},", ",1a,")))
    add("negative speed", sent(rmc(k).replace(f",{700 + k}.000,", f",-{700 + k}.000,")))
    add("course 400", sent(rmc(k, crs="400.00")))
    add("hour 25", sent(rmc(k, hmsv="251000.00")))
    add("month 13", sent(rmc(k, date="151326")))
    add("date 5 digits", sent(rmc(k, date="15032")))
    add("GGA quality letter", sent(gga(k, q="x")))
    add(
        "NUL inside sentence",
        (f"${gga(k)[:20]}\0{gga(k)[21:]}*{cks(gga(k))}\r\n").encode("latin-1"),
    )
    add("all empty GGA", sent("GNGGA,,,,,,,,,,,,,,"))
    add("RMC A all empty", sent("GNRMC,,A,,,,,,,,,,"))
    add(
        "proprietary PUBX",
        sent(
            f"PUBX,00,{hms},6612.34567,S,07145.67890,W,{7000 + k}.0,G3,1.0,1.0,0.0,0.0,0.0,,1.0,1.0,1.0,{50 + k},0,0"
        ),
    )
    add("unknown ZDA", sent(f"GNZDA,{hms},15,03,2026,00,00"))
    add("6-char address GNGGAX", sent(gga(k).replace("GNGGA", "GNGGAX")))
    return cases


def sc_bad():
    tr = Track(
        Coord(41, 740741, 5, True, 2), Coord(71, 4592593, 5, True, 3), 81234, 0, 0
    )
    t = utc(2026, 3, 15, 12, 0, 0)
    i = 0
    data, exp = good_after(tr, t, i)
    yield 1.0, "good first", data, exp
    for k, name, bad in bad_cases(t):
        t += dt.timedelta(seconds=1)
        i += 1
        yield 1.0, f"bad {k} {name}", bad, None
        data, exp = good_after(tr, t, i)
        yield 0.3, f"good after {k}", data, exp
    # line-ending and noise variants of good epochs; each is followed by a CRLF epoch
    variants = [
        ("LF only", lambda tr, t: epoch(tr, t, "GN", ending="\n")),
        ("CR only", lambda tr, t: epoch(tr, t, "GN", ending="\r")),
        (
            "garbage with NUL then good sentences on the same line",
            lambda tr, t: (
                bytes([0, 0xFF, 0x13, 0, 0x80]) * 6 + epoch(tr, t, "GN")[0],
                epoch(tr, t, "GN")[1],
            ),
        ),
        (
            "garbage without NUL then good sentences on the same line",
            lambda tr, t: (
                bytes([0xFF, 0x13, 0x80, 0x41]) * 6 + epoch(tr, t, "GN")[0],
                epoch(tr, t, "GN")[1],
            ),
        ),
        (
            "binary noise burst with line ends then good",
            lambda tr, t: (
                bytes(random.Random(2).randrange(0, 256) for _ in range(500))
                + b"\r\n"
                + epoch(tr, t, "GN")[0],
                epoch(tr, t, "GN")[1],
            ),
        ),
        ("lowercase checksum hex", lambda tr, t: lower_cks(*epoch(tr, t, "GN"))),
        (
            "8 noise bytes with NUL before the sentence",
            lambda tr, t: (
                bytes([0, 0xFF, 0x13, 0, 0x80, 0x24, 0x41, 0x2A])
                + epoch(tr, t, "GN")[0],
                epoch(tr, t, "GN")[1],
            ),
        ),
        (
            "8 noise bytes without NUL before the sentence",
            lambda tr, t: (
                bytes([0xFF, 0x13, 0x80, 0x41, 0x42, 0x24, 0x47, 0x50])
                + epoch(tr, t, "GN")[0],
                epoch(tr, t, "GN")[1],
            ),
        ),
    ]
    for name, fn in variants:
        t += dt.timedelta(seconds=1)
        i += 1
        tr.advance(i)
        data, exp = fn(tr, t)
        exp["variant"] = name
        yield 1.0, f"variant {name}", data, exp
        t += dt.timedelta(seconds=1)
        i += 1
        data, exp = good_after(tr, t, i)
        yield 1.0, f"good after variant {name}", data, exp


def bad2_cases(t: dt.datetime):
    """Edge cases the parser's stricter checks target; same markers as bad_cases."""
    hms = t.strftime("%H%M%S") + ".00"
    pos = "6612.34567,S,07145.67890,W"
    out = []
    for k, (name, body, tail) in enumerate(
        [
            ("RMC status X", f"GNRMC,{hms},X,{pos},700.000,45.00,150326,,,A,V", ""),
            ("RMC status AA", f"GNRMC,{hms},AA,{pos},701.000,45.00,150326,,,A,V", ""),
            (
                "time fraction letters",
                f"GNRMC,120000.x,A,{pos},702.000,45.00,150326,,,A,V",
                "",
            ),
            (
                "time ends in a dot",
                f"GNRMC,120000.,A,{pos},703.000,45.00,150326,,,A,V",
                "",
            ),
            ("date 30 Feb", f"GNRMC,{hms},A,{pos},704.000,45.00,300226,,,A,V", ""),
            ("date 29 Feb 2027", f"GNRMC,{hms},A,{pos},705.000,45.00,290227,,,A,V", ""),
            (
                "text after the checksum",
                f"GNGGA,{hms},{pos},1,56,7.06,7006.0,M,-21.3,M,,",
                "XYZ",
            ),
            (
                "latitude without hemisphere",
                f"GNGGA,{hms},6612.34567,,07145.67890,W,1,57,7.07,7007.0,M,-21.3,M,,",
                "",
            ),
            (
                "empty latitude, longitude present",
                f"GNGGA,{hms},,,07145.67890,W,1,58,7.08,7008.0,M,-21.3,M,,",
                "",
            ),
            ("satellites 8.5", f"GNGGA,{hms},{pos},1,8.5,7.09,7009.0,M,-21.3,M,,", ""),
            ("quality 1.0", f"GNGGA,{hms},{pos},1.0,60,7.10,7010.0,M,-21.3,M,,", ""),
        ]
    ):
        out.append((k, name, f"${body}*{cks(body)}{tail}\r\n".encode()))
    return out


def sc_bad2():
    tr = Track(
        Coord(41, 740741, 5, True, 2), Coord(71, 4592593, 5, True, 3), 81234, 0, 0
    )
    t = utc(2026, 3, 15, 12, 0, 0)
    data, exp = good_after(tr, t, 0)
    yield 1.0, "good first", data, exp
    for k, name, bad in bad2_cases(t):
        t += dt.timedelta(seconds=1)
        yield 1.0, f"bad {k} {name}", bad, None
        data, exp = good_after(tr, t, k + 1)
        yield 0.3, f"good after {k}", data, exp


def lower_cks(data: bytes, exp: dict) -> tuple[bytes, dict]:
    out = b""
    for line in data.split(b"\r\n"):
        if b"*" in line:
            body, c = line.rsplit(b"*", 1)
            line = body + b"*" + c.lower()
        out += line + b"\r\n" if line else b""
    return out, exp


def sc_time():
    tr = Track(
        Coord(41, 740741, 5, True, 2), Coord(71, 4592593, 5, True, 3), 81234, 0, 0
    )
    t = utc(2028, 2, 28, 23, 59, 45)
    for i in range(30):
        tr.advance(i)
        data, exp = epoch(tr, t, "GN", full=False)
        yield 1.0, f"leap {i}", data, exp
        t += dt.timedelta(seconds=1)
    t = utc(2026, 12, 31, 23, 59, 40)
    for i in range(40):
        tr.advance(i)
        data, exp = epoch(tr, t, "GN", full=False)
        yield 1.0, f"yearend {i}", data, exp
        t += dt.timedelta(seconds=1)


def sc_load(seconds: float):
    tr = Track(
        Coord(41, 740741, 5, True, 2), Coord(71, 4592593, 5, True, 3), 10000, 0, 0
    )
    t = utc(2026, 3, 15, 12, 0, 0)
    n = int(seconds * 10)
    for i in range(n):
        tr.advance(i, alt_step=1)
        data, exp = epoch(tr, t + dt.timedelta(milliseconds=100 * i), "GN")
        yield (
            0.1,
            f"load {i}",
            data,
            ({"load_alt": fmt_alt(tr.alt_cm)} if i % 100 == 0 else None),
        )


def epoch_custom(
    tr: Track,
    t: dt.datetime,
    frac: str = ".00",
    geoid: str = "-21.3",
    fix: bool = True,
    rmc: bool = True,
    alt: str | None = None,
    sats: int | None = None,
    kn: str | None = None,
):
    """RMC + GGA with a chosen time fraction and GGA field 11; alt/sats/kn override for marker values."""
    hms = t.strftime("%H%M%S") + frac
    dmy = t.strftime("%d%m%y")
    lat, lon = tr.lat, tr.lon
    pos = (
        f"{lat.text()},{hemis(lat, 'N', 'S')},{lon.text()},{hemis(lon, 'E', 'W')}"
        if fix
        else ",,,"
    )
    kn = kn or f"{tr.spd_e3 // 1000}.{tr.spd_e3 % 1000:03d}"
    crs = f"{tr.crs_e2 // 100}.{tr.crs_e2 % 100:02d}"
    hdop = f"{tr.hdop_e2 // 100}.{tr.hdop_e2 % 100:02d}"
    alt = alt or (fmt_alt(tr.alt_cm) if fix else "")
    sats = tr.sats if sats is None else sats
    out = b""
    if rmc:
        out += sent(
            f"GNRMC,{hms},{'A' if fix else 'V'},{pos},{kn if fix else ''},{crs if fix else ''},{dmy},,,"
            f"{'A' if fix else 'N'},V"
        )
    out += sent(
        f"GNGGA,{hms},{pos},{1 if fix else 0},{sats:02d},{hdop},{alt},M,{geoid},M,,"
    )
    exp = {
        "t": t.strftime("%H%M%S"),
        "d": dmy,
        "talker": "GN",
        "fix": int(fix),
        "lat": str(lat.exact()),
        "lon": str(lon.exact()),
        "alt": alt,
        "kn": kn,
        "crs": crs,
        "sat": sats,
        "hdop": hdop,
    }
    return out, exp


def ms_expect(frac: str) -> int:
    digits = frac[1:4] if frac.startswith(".") else ""
    return int((digits + "000")[:3]) if digits else 0


def sc_ms():
    """Time fractions -> GPSData::millisecond; malformed fractions carry markers; then 10 Hz with 100 ms steps."""
    tr = Track(
        Coord(41, 740741, 5, True, 2), Coord(71, 4592593, 5, True, 3), 81234, 0, 0
    )
    t = utc(2026, 3, 15, 12, 0, 0)
    for i, frac in enumerate(
        ["", ".0", ".5", ".25", ".123", ".1234567", ".00", ".999", ".05", ".1"]
    ):
        tr.advance(i)
        data, exp = epoch_custom(tr, t, frac)
        exp["ms"] = ms_expect(frac)
        exp["frac"] = frac or "none"
        yield 1.0, f"ms {frac or 'none'}", data, exp
        t += dt.timedelta(seconds=1)
    for k, frac in enumerate([".", ".x", ".1a", ".-5", ". 5", ".5."]):
        tr.advance(k)
        data, _ = epoch_custom(
            tr, t, frac, alt=f"{7000 + k}.0", sats=50 + k, kn=f"{700 + k}.000"
        )
        yield 1.0, f"bad {k} fraction '{frac}'", data, None
        t += dt.timedelta(seconds=1)
        tr.advance(k)
        data, exp = epoch_custom(tr, t, ".00")
        exp["ms"] = 0
        yield 0.3, f"good after {k}", data, exp
        t += dt.timedelta(seconds=1)
    for i in range(40):
        tr.advance(i)
        tt = t + dt.timedelta(milliseconds=100 * i)
        frac = f".{(tt.microsecond // 10000):02d}"
        data, exp = epoch_custom(tr, tt, frac)
        exp["ms"] = ms_expect(frac)
        yield 0.1, f"ms10hz {i}", data, exp


def sc_geoid():
    """GGA field 11: empty first, then values, no-fix GGA with a value, empty again, then malformed with markers."""
    tr = Track(
        Coord(41, 740741, 5, True, 2), Coord(71, 4592593, 5, True, 3), 81234, 0, 0
    )
    t = utc(2026, 3, 15, 12, 0, 0)
    seq = [("", None)] * 3 + [
        ("-21.3", -21300),
        ("46.9", 46900),
        ("0.0", 0),
        ("-0.125", -125),
        ("12.3456", 12345),
        ("100", 100000),
        ("-0.5", -500),
    ]
    i = 0
    for g, e3 in seq:
        tr.advance(i)
        data, exp = epoch_custom(tr, t, ".00", geoid=g)
        exp["geoid"] = "none" if e3 is None else e3
        yield 1.0, f"geoid '{g}'", data, exp
        t += dt.timedelta(seconds=1)
        i += 1
    for _ in range(2):
        data, exp = epoch_custom(tr, t, ".00", geoid="55.5", fix=False, rmc=False)
        yield 1.0, "geoid nofix '55.5'", data, None
        t += dt.timedelta(seconds=1)
    tr.advance(i)
    data, exp = epoch_custom(tr, t, ".00", geoid="")
    exp["geoid"] = "keep"
    yield 1.0, "geoid empty after values", data, exp
    t += dt.timedelta(seconds=1)
    for k, g in enumerate(["1a", "4.5.6", "+3.0", "--5", "M", "1.2e3"]):
        tr.advance(k)
        data, _ = epoch_custom(
            tr, t, ".00", geoid=g, rmc=False, alt=f"{7000 + k}.0", sats=50 + k
        )
        yield 1.0, f"bad {k} geoid '{g}'", data, None
        t += dt.timedelta(seconds=1)
        tr.advance(k)
        data, exp = epoch_custom(tr, t, ".00", geoid="-21.3")
        exp["geoid"] = -21300
        yield 0.3, f"good after {k}", data, exp
        t += dt.timedelta(seconds=1)


def sc_age():
    """10 s of fixes, 15 s of no-fix GGA only (satellites keep changing), then 6 s of fixes, at 1 Hz."""
    tr = Track(
        Coord(41, 740741, 5, True, 2), Coord(71, 4592593, 5, True, 3), 81234, 0, 0
    )
    t = utc(2026, 3, 15, 12, 0, 0)
    for i in range(10):
        tr.advance(i)
        data, exp = epoch_custom(tr, t, ".00")
        yield 1.0, f"age-fix {i}", data, exp
        t += dt.timedelta(seconds=1)
    for i in range(15):
        data, _ = epoch_custom(
            tr, t, ".00", fix=False, rmc=False, sats=3 + i % 3, geoid=""
        )
        yield 1.0, f"age-nofix {i}", data, None
        t += dt.timedelta(seconds=1)
    for i in range(6):
        tr.advance(i)
        data, exp = epoch_custom(tr, t, ".00")
        yield 1.0, f"age-refix {i}", data, exp
        t += dt.timedelta(seconds=1)


def sc_replay(path: str):
    """Raw NMEA recorded from a real receiver (one epoch ends at each GLL line) at 1 Hz, then 15 fix epochs."""
    lines = [ln for ln in Path(path).read_bytes().split(b"\n") if ln.strip()]
    if lines and not lines[0].startswith(b"$"):
        lines = lines[1:]  # partial first line of the recording
    block = b""
    n = 0
    for ln in lines:
        block += ln.rstrip(b"\r") + b"\r\n"
        if b"GLL" in ln:
            yield 1.0, f"replay {n}", block, None
            block, n = b"", n + 1
    tr = Track(
        Coord(41, 740741, 5, True, 2), Coord(71, 4592593, 5, True, 3), 81234, 0, 0
    )
    t = utc(2026, 3, 15, 12, 0, 0)
    for i in range(15):
        tr.advance(i)
        data, exp = epoch(tr, t, "GN")
        yield 1.0, f"fix {i}", data, exp
        t += dt.timedelta(seconds=1)


SCENARIOS = {
    "values": sc_values,
    "nofix": sc_nofix,
    "bad": sc_bad,
    "time": sc_time,
    "bad2": sc_bad2,
    "ms": sc_ms,
    "geoid": sc_geoid,
    "age": sc_age,
}


def stamp() -> str:
    now = time.time()
    return (
        time.strftime("[%H:%M:%S", time.localtime(now))
        + f".{int(now * 1000) % 1000:03d}]"
    )


def run(a: argparse.Namespace) -> None:
    import serial

    if a.scenario == "load":
        steps = list(sc_load(a.seconds))
    elif a.scenario == "replay":
        steps = list(sc_replay(a.replay_file))
    else:
        steps = list(SCENARIOS[a.scenario]())
    s = serial.Serial(port=None, baudrate=a.baud, timeout=0.05)
    s.port = a.port
    s.open()
    out = Path(a.out).open(  # noqa: SIM115
        "a" if a.append else "w", encoding="utf-8", errors="replace"
    )
    lock = threading.Lock()
    stop = threading.Event()

    def log(text: str) -> None:
        with lock:
            out.write(f"{stamp()}{text}\n")
            out.flush()

    def reader() -> None:
        buf = b""
        while not stop.is_set():
            try:
                chunk = s.read(4096)
            except Exception as e:  # noqa: BLE001
                log(f"[capture] read error {e}")
                time.sleep(0.2)
                continue
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                line = line.replace(b"\x1b", b"").rstrip(b"\r")
                line = re.sub(rb"\[[0-9;]*m", b"", line)
                log(line.decode("utf-8", "replace"))

    if a.reset:
        s.dtr = False
        s.rts = True
        time.sleep(0.1)
        s.rts = False
    th = threading.Thread(target=reader, daemon=True)
    th.start()
    log(
        f"[feed] scenario {a.scenario} baud {a.baud} steps {len(steps)} quiet {a.quiet}"
    )
    time.sleep(a.quiet)
    nbytes = 0
    t_next = time.monotonic()
    late = 0
    for delay, label, data, exp in steps:
        t_next += delay
        wait = t_next - time.monotonic()
        if wait > 0:
            time.sleep(wait)
        else:
            late += 1
        s.write(data)
        nbytes += len(data)
        if a.scenario != "load" or exp is not None:
            log(f"[feed] {label} bytes={len(data)}")
        if exp is not None:
            log("[exp] " + " ".join(f"{k}={v}" for k, v in exp.items()))
    s.flush()
    log(f"[feed] done bytes={nbytes} late={late}")
    time.sleep(a.tail)
    stop.set()
    th.join(1)
    s.close()
    out.close()


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("port")
    ap.add_argument("out")
    ap.add_argument("scenario", choices=[*SCENARIOS, "load", "replay"])
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--reset", action="store_true")
    ap.add_argument("--append", action="store_true")
    ap.add_argument(
        "--quiet", type=float, default=4.0, help="seconds of no input after open/reset"
    )
    ap.add_argument("--tail", type=float, default=4.0)
    ap.add_argument("--seconds", type=float, default=600.0, help="load duration")
    ap.add_argument(
        "--replay-file",
        default=str(Path(__file__).with_name("sim7670g-nofix-sample.nmea")),
        help="raw NMEA recording for the replay scenario",
    )
    a = ap.parse_args()
    run(a)


if __name__ == "__main__":
    main()
