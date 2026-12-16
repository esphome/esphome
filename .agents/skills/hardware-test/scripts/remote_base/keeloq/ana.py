"""ana.py SERIAL: per MARK case, frames sent and KeeLoq triggers per receiver, with the decoded fields.

Prints `case sent kq wide all dumper fields`, with every distinct decoded-field combination, and checks for reboots
(boot banner after the first MARK) and the `[mark]: DONE` line; exits 1 when a reboot is seen, there is not
exactly one DONE, hcs_plain or kq_tx (plain frames every build decodes) is missing or got no TRIG or
`Received Keeloq` line, or any o_* (other protocol) case got a KeeLoq TRIG or `Received Keeloq` line.
Other-protocol decodes are listed before the fields in any case that has them; o_* cases are also summed
into one `others` row.
"""

import collections
import pathlib
import re
import sys

MARK = re.compile(r"MARK (\S+)")
TRIG = re.compile(r"TRIG (\w+) (enc=\S+ addr=\S+ cmd=\S+ vlow=\S+ rep=\S+ suffix=\S+)")
# Only the `ESP_LOGI("mark", "DONE")` line; genrun.sh greps the same pattern.
DONE = re.compile(r"\[mark(:[0-9]+)?\]: DONE([^A-Za-z0-9_]|$)")


def main() -> None:
    seg = "boot"
    sent: collections.Counter = collections.Counter()
    trig: dict = collections.defaultdict(collections.Counter)
    fields: dict = collections.defaultdict(collections.Counter)
    dumper: collections.Counter = collections.Counter()
    other: dict = collections.defaultdict(collections.Counter)
    order: list[str] = []
    boots = done = 0
    for line in (
        pathlib.Path(sys.argv[1])
        .read_text(encoding="utf-8", errors="replace")
        .splitlines()
    ):
        if order and (
            "rst:" in line
            or "Boot cause" in line
            or "ets Jan" in line
            or "Running through setup" in line
        ):
            boots += 1
        if DONE.search(line):
            done += 1
        if m := MARK.search(line):
            seg = m.group(1)
            if seg not in sent:
                order.append(seg)
            sent[seg] += 1
            continue
        if m := TRIG.search(line):
            trig[seg][m.group(1)] += 1
            fields[seg][f"{m.group(1)}:{m.group(2)}"] += 1
        elif "Received Keeloq" in line:
            dumper[seg] += 1
        elif (r := re.search(r"Received (\w+)", line)) and r.group(1) not in (
            "Pronto",
            "Raw",
        ):
            other[seg][r.group(1)] += 1
    print(f"boot lines after the first MARK={boots} done={done}")
    print(
        f"{'case':14} {'sent':>4} {'kq':>4} {'wide':>4} {'all':>4} {'dump':>4}  fields"
    )
    tot = collections.Counter()
    falsedec = []
    for c in order + (["boot"] if trig.get("boot") else []):
        t = trig[c]
        if c.startswith("o_"):
            if sum(t.values()) or dumper[c]:
                falsedec.append(c)
            tot["sent"] += sent[c]
            for k in ("kq", "wide", "all"):
                tot[k] += t[k]
            tot["dump"] += dumper[c]
        f = "; ".join(f"{k} x{v}" for k, v in fields[c].most_common())
        if other[c]:
            f = " ".join(f"{k}:{v}" for k, v in other[c].most_common()) + (
                f" | {f}" if f else ""
            )
        print(
            f"{c:14} {sent[c]:4} {t['kq']:4} {t['wide']:4} {t['all']:4} {dumper[c]:4}  {f}"
        )
    print(
        f"{'others':14} {tot['sent']:4} {tot['kq']:4} {tot['wide']:4} {tot['all']:4} {tot['dump']:4}"
    )
    missing = [c for c in ("hcs_plain", "kq_tx") if not sent[c]]
    if missing:
        print(f"FAIL: required case missing (no MARK): {', '.join(missing)}")
    nodec = [
        c
        for c in ("hcs_plain", "kq_tx")
        if sent[c] and not sum(trig[c].values()) and not dumper[c]
    ]
    if nodec:
        print(f"FAIL: no KeeLoq decode in {', '.join(nodec)}")
    if falsedec:
        print(f"FAIL: false KeeLoq decode in {', '.join(falsedec)}")
    if boots or done != 1:
        print(
            f"FAIL: {boots} boot lines after the first MARK, {done} DONE (want 0 and 1)"
        )
    if boots or done != 1 or missing or nodec or falsedec:
        sys.exit(1)


if __name__ == "__main__":
    main()
