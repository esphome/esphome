"""ana.py CLIENT_LOG [SERVER_LOG]: one line per blkcli RES step; each successful download is paired, in order, with
the server's SRVDL line (byte count, CRC and pattern errors), then the client's DONE and SEQ lines and the server's
SDO server and last STAT lines. A download that timed out after sending every byte takes its own SRVDL line when the
server logged one (its answer was lost), so it cannot shift the pairs; a server abort means no SRVDL line. Exit 1 on a FAIL step, a download without a
matching SRVDL line, or fewer DONE lines than the plan's repeat count."""

import pathlib
import re
import sys


def lines(path: str) -> list[str]:
    return pathlib.Path(path).read_text(encoding="utf-8", errors="replace").splitlines()


cli = lines(sys.argv[1])
srv = lines(sys.argv[2]) if len(sys.argv) > 2 else []
dls = [
    dict(re.findall(r"(\w+)=(-?[0-9a-f]+)", x.split("SRVDL", 1)[1]))
    for x in srv
    if "SRVDL" in x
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
di = 0
bad = 0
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
        and int(kv["pos"])
        >= int(kv["size"])  # every byte sent, only the final answer missing
        and di < len(dls)
        and int(dls[di]["n"]) == int(kv["size"])
    ):
        extra = (
            f"srv: SRVDL {di + 1} taken by this timed-out step (its answer was lost)"
        )
        di += 1
    elif name.startswith(DL_STEPS) and kv["why"] == "ok":
        if di < len(dls):
            d = dls[di]
            di += 1
            ok = (
                int(d["n"]) == int(kv["size"])
                and d["bad"] == "0"
                and (name.startswith("sdl") or d["crc"] == kv["crc"])
            )
            extra = f"srv n={d['n']} crc={d['crc']} bad={d['bad']} chunks={d['chunks']} -> {'MATCH' if ok else 'MISMATCH'}"
            bad += not ok
        else:
            extra = "srv: no SRVDL line"
            bad += bool(srv)
    print(
        f"{st:4} {name:14} {kv['why']:12} size={kv['size']:>6} Bps={kv['Bps']:>6} blk={kv['blk']:9} "
        f"blocks={kv['blocks']:>4} short={kv['short']:>3} resent={kv['resent']:>4} tmo={kv['tmo']:>3} "
        f"ooo={kv['ooo']:>4} bad={kv['bad']} abort={kv['abort']} ackwait={kv['ackwait_max']} {extra}"
    )
print("SRVDL lines:", len(dls), "used:", di, "SRVUL lines:", n_ul)
rep = [int(m[1]) for x in cli if (m := re.search(r"CLIREADY .*repeat=(\d+)", x))]
done = sum("DONE round=" in x for x in cli)
if not rep or done < rep[-1]:
    want = rep[-1] if rep else "? (no CLIREADY line)"
    print(f"INCOMPLETE: {done} DONE lines, want {want}")
    bad += 1
for x in cli:
    if "DONE" in x or " SEQ " in x:
        print(x[-300:])
for x in srv:
    if "SDO server" in x:
        print(x)
if stats := [x for x in srv if "STAT" in x]:
    print(stats[-1])
sys.exit(1 if bad else 0)
