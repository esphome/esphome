"""ana.py CLIENT_LOG [SERVER_LOG]: one line per blkcli RES step; each completed download is paired, in order, with the
server's SRVDL line (byte count, CRC and pattern errors), then the client's DONE and SEQ lines and the server's SDO
server and last STAT lines. A download that timed out after its last data takes the next SRVDL line of its size when
there is one (its answer was lost), but that pairing is a guess, so later pairs are marked uncertain; a server abort
means no SRVDL line. Exit 1 on a FAIL step, a download without a matching SRVDL line, a DONE line with fail over 0,
fewer RES or DONE lines than the plan's steps and repeat count, a client or server reboot (also a lost server port
after CLIREADY), a SRVDL line no step took, or a stimulus run that sent no frames, had more failed sends than sent
frames, or whose server logged no STIM line or counted none. The leading SRVDL lines stamped before the client's CLIREADY are skipped (run.sh captures both
with --ms)."""

import itertools
import pathlib
import re
import sys


def lines(path: str) -> list[str]:
    return pathlib.Path(path).read_text(encoding="utf-8", errors="replace").splitlines()


def stamp(x: str) -> str:
    return m[1] if (m := re.match(r"\[([\d:.]+)\]", x)) else ""


cli = lines(sys.argv[1])
srv = lines(sys.argv[2]) if len(sys.argv) > 2 else []
ready = [x for x in cli if "CLIREADY" in x]
# a Pico server is captured from its own boot, so a download the client finished before its reset is dropped
t_ready = stamp(ready[0]) if ready else ""
# skip only the leading lines, so a run that crosses midnight keeps its later ones
dls = [
    dict(re.findall(r"(\w+)=(-?[0-9a-f]+)", x.split("SRVDL", 1)[1]))
    for x in itertools.dropwhile(
        lambda x: stamp(x) < t_ready, (x for x in srv if "SRVDL" in x)
    )
]
n_ul = sum("SRVUL" in x for x in srv)
DL_STEPS = (
    "bdl",
    "sdl",
    "after-c",
    "after-n",
    "after-b",
    "after-p",
    "f-drop",
    "f-withhold",
    "f-pause",
)
COMPLETED = (
    "ok",
    "fault-not-injected",
    "crc-not-negotiated",
)  # the server saw the whole transfer
di = 0
bad = 0
unsure = False
for x in cli:
    if not (m := re.search(r"RES (\w+) (\S+) (.*)", x)):
        continue
    st, name, rest = m.groups()
    kv = dict(re.findall(r"(\w+)=(\S+)", rest))
    extra = ""
    bad += st != "PASS"
    if (
        name.startswith(DL_STEPS)
        and kv["why"] == "timeout"
        # all data sent (a segmented step's pos lags its last segment), only the final answer missing
        and int(kv["pos"]) + (7 if name.startswith("sdl") else 0) >= int(kv["size"])
        and di < len(dls)
        and int(dls[di]["n"]) == int(kv["size"])
    ):
        extra = f"srv: SRVDL {di + 1} taken by this timed-out step (a guess; later pairs are uncertain)"
        di += 1
        unsure = True
    elif name.startswith(DL_STEPS) and kv["why"] in COMPLETED:
        if di < len(dls):
            d = dls[di]
            di += 1
            ok = (
                int(d["n"]) == int(kv["size"])
                and d["bad"] == "0"
                and (name.startswith("sdl") or d["crc"] == kv["crc"])
            )
            extra = f"srv n={d['n']} crc={d['crc']} bad={d['bad']} chunks={d['chunks']} -> {'MATCH' if ok else 'MISMATCH'}"
            extra += " (uncertain)" if unsure else ""
            bad += not ok
        else:
            extra = "srv: no SRVDL line"
            bad += len(sys.argv) > 2
    print(
        f"{st:4} {name:14} {kv['why']:12} size={kv['size']:>6} Bps={kv['Bps']:>6} blk={kv['blk']:9} "
        f"blocks={kv['blocks']:>4} short={kv['short']:>3} resent={kv['resent']:>4} tmo={kv['tmo']:>3} "
        f"ooo={kv['ooo']:>4} bad={kv['bad']} abort={kv['abort']} ackwait={kv['ackwait_max']} {extra}"
    )
print("SRVDL lines:", len(dls), "used:", di, "SRVUL lines:", n_ul)
if srv and di < len(dls):  # the server finished a download no step accounted for
    print(f"UNUSED SRVDL lines: {len(dls) - di}")
    bad += 1
xfer = itertools.dropwhile(
    lambda x: stamp(x) < t_ready or ("SRVDL" not in x and "SRVUL" not in x), srv
)
if any("SRVREADY" in x for x in xfer):
    print("server rebooted after its first transfer")
    bad += 1
# a Pico server's reboot drops its USB port, and the one-shot SRVREADY can fall in the reopen gap
if any("[capture] port lost" in x and stamp(x) >= t_ready for x in srv):
    print("server capture interrupted after CLIREADY (reboot?)")
    bad += 1
rep = [
    (int(m[1]), int(m[2]))
    for x in cli
    if (m := re.search(r"CLIREADY .*steps=(\d+) .*repeat=(\d+)", x))
]
done = sum("DONE round=" in x for x in cli)
nres = sum(bool(re.search(r"RES \w+ \S+ ", x)) for x in cli)
if not rep or done < rep[-1][1] or nres < rep[-1][0] * rep[-1][1]:
    want = (
        f"{rep[-1][0] * rep[-1][1]} RES, {rep[-1][1]} DONE"
        if rep
        else "? (no CLIREADY line)"
    )
    print(f"INCOMPLETE: {nres} RES and {done} DONE lines, want {want}")
    bad += 1
if len(ready) > 1:  # the counts would span boots
    print(f"client rebooted: {len(ready)} CLIREADY lines")
    bad += 1
if dfail := [
    x
    for x in cli
    if (m := re.search(r"DONE round=\d+ pass=\d+ fail=(\d+)", x)) and m[1] != "0"
]:
    print(f"DONE with failures: {dfail[-1][-120:]}")
    bad += 1
for x in cli:
    if "DONE" in x or " SEQ " in x:
        print(x[-300:])
for x in srv:
    if "SDO server" in x:
        print(x)
if stats := [x for x in srv if "STAT" in x]:
    print(stats[-1])
stim = [x for x in srv if "STIM pdo_rx=" in x]
if stim:
    print(stim[-1])
if (
    sd := [m for x in cli if (m := re.search(r"stim_sent=(\d+) stim_fail=(\d+)", x))]
) and (sd[-1][1] != "0" or sd[-1][2] != "0"):
    rx = re.search(r"pdo_rx=(\d+)", stim[-1]) if stim else None
    if sd[-1][1] == "0" or (srv and (rx is None or rx[1] == "0")):
        print("STIMULUS NOT DELIVERED: client sent none or the server counted none")
        bad += 1
    # most sends refused: the load never reached the bus
    elif int(sd[-1][2]) > int(sd[-1][1]):
        print("STIMULUS MOSTLY REFUSED: more failed sends than sent frames")
        bad += 1
sys.exit(1 if bad else 0)
