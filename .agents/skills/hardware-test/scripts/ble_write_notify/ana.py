"""ana.py LABEL...: counts from LABEL-cen.txt and LABEL-peri.txt; exits 1 on a crash line, no characteristic write,
a peripheral write of the W Missing byte or fewer than three central service searches (one per round)."""

from collections import Counter
from pathlib import Path
import re
import sys

PATTERNS = {
    "client 'Characteristic not found'": "esp32_ble_client.*Characteristic not found",
    "client 'Write to handle 0x0000 failed'": "Write to handle 0x0000 failed",
    "client other write failed": r"Write to handle 0x(?!0000)[0-9a-f]+ failed",
    "write action not found": "ble_write_action.*was not found",
    "write action 'not connected'": "Cannot write to BLE characteristic - not connected",
    "binary output not found": "ble_binary_output.*was not found",
    "binary output 'Not connected'": "Not connected to BLE client",
    "on_connect": "CLI on_connect",
    "on_disconnect": "CLI on_disconnect",
    "sensor values": "CLI notif value",
    "anova 'Not an Anova'": "Not an Anova",
    "anova poll incomplete": "Poll cycle incomplete",
    "anova units": "Anova units is",
    "write chain done": "chain done",
    "W Missing chain done": "W Missing chain done",
}
WRITE = re.compile(
    r"SRV WRITE handle=(0x[0-9a-f]+) type=(\w+) len=\d+ prep=\d data=([0-9A-F ]*)"
)
HANDLE = re.compile(r"handle=(0x[0-9a-f]+)")
WCE = re.compile(r"handle=(0x[0-9a-f]+) status=(\d+)")
# notify subscription writes to the CCCD; the test payloads never use these bytes
CCCD_DATA = {"00 00", "01 00", "02 00"}
# only W Missing sends this byte, so it must never reach the peripheral
MISSING_DATA = "C1"
# no rst:0x: the --reset boot and P Restart print it on a healthy run
CRASH = re.compile(r"Guru|panic|abort\(\)|Backtrace|LoadProhibited|StoreProhibited")


def by_handle(lines: list[str], marker: str) -> dict[str, int]:
    return dict(
        Counter(m[1] for ln in lines if marker in ln and (m := HANDLE.search(ln)))
    )


def main(labels: list[str]) -> int:
    rc = 0
    for n in labels:
        cen = (
            Path(f"{n}-cen.txt")
            .read_text(encoding="utf-8", errors="replace")
            .splitlines()
        )
        peri = (
            Path(f"{n}-peri.txt")
            .read_text(encoding="utf-8", errors="replace")
            .splitlines()
        )
        c: Counter[str] = Counter()
        writes: Counter[tuple[str, ...]] = Counter()
        for ln in peri:
            if m := WRITE.search(ln):
                writes[(m[1], m[2], m[3].strip())] += 1
            c["peri connects"] += "SRV CONNECT" in ln
            c["peri anova replies"] += "ANOVA reply" in ln
            c["peri FFE1 marker notifies"] += "FFE1 other write" in ln
        for k, p in PATTERNS.items():
            c[k] = sum(1 for ln in cen if re.search(p, ln))
        c["central crash lines"] = sum(1 for ln in cen if CRASH.search(ln))
        c["peri crash lines"] = sum(1 for ln in peri if CRASH.search(ln))
        wce = Counter(
            m.groups() for ln in cen if "WRITE_CHAR_EVT" in ln and (m := WCE.search(ln))
        )
        hlp = Counter(
            re.sub(r"^\[[^]]*\]\[I\]\[helper:\d+\]: ", "", ln)
            for ln in cen
            if "HLP " in ln
        )
        print(f"===== {n}")
        for k, v in c.items():
            print(f"  {k}: {v}")
        print("  REG_FOR_NOTIFY by handle:", by_handle(cen, "REG_FOR_NOTIFY handle"))
        print("  NOTIFY by handle:", by_handle(cen, "CLI NOTIFY handle"))
        print("  WRITE_CHAR_EVT (handle,status):", dict(wce))
        print("  helper lines:", dict(hlp))
        print("  peripheral writes:")
        for k, v in sorted(writes.items()):
            print(f"    {k}: {v}")
        crashes = c["central crash lines"] + c["peri crash lines"]
        char_writes = sum(v for k, v in writes.items() if k[2] not in CCCD_DATA)
        # the connect, the reconnect after P Restart and the one after P Drop each search the services
        searches = sum(1 for ln in cen if "CLI SEARCH_CMPL" in ln)
        missing = sum(v for k, v in writes.items() if k[2] == MISSING_DATA)
        if crashes or not char_writes or searches < 3 or missing:
            print(
                f"FAIL {n}: {crashes} crash lines, {char_writes} characteristic writes, "
                f"{searches} central service searches, {missing} W Missing writes"
            )
            rc = 1
    return rc


sys.exit(main(sys.argv[1:]))
