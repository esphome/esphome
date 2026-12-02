"""sx1231_spcmp.py A.txt B.txt: compare SP records (MOSI|MISO per chip select window) of two runs."""

from collections import defaultdict
import pathlib
import re
import sys

R = re.compile(
    r"SP s=(\d+) from=([AB]) radio=([AB]) i=(\d+) rep=(\d+) n=(\d+) ([0-9a-f]*)\|([0-9a-f]*)"
)
S = re.compile(
    r"SPSUM s=(\d+) from=([AB]) radio=([AB]) windows=(\d+) entries=(\d+) ovf=(\d+) longw=(\d+)"
)
P6 = re.compile(r"P6RESULT (.*)")
MUST_BE_ZERO = (
    "bad_bytes",
    "bad_rssi",
    "bad_snr",
    "bad_refuse",
    "extra",
    "lost",
    "tx_err",
)
REFUSED = 3  # wrong-size sends at fixed L=1, 32, 64


def load(p: str) -> tuple[dict[tuple, list[tuple]], dict[tuple, tuple], list[str]]:
    d, sums, problems, done, res = defaultdict(list), {}, [], False, set()
    for line in (
        pathlib.Path(p).read_text(encoding="utf-8", errors="replace").splitlines()
    ):
        done = done or "P6DONE" in line
        if m := P6.search(line):
            for kv in m[1].split():
                k, _, v = kv.partition("=")
                res.add(k)
                if k in MUST_BE_ZERO and any(int(x) for x in v.split("/")):
                    problems.append(f"{p}: P6RESULT {kv}")
                if k == "refused" and int(v) != REFUSED:
                    problems.append(f"{p}: P6RESULT {kv}, expected {REFUSED}")
        if m := R.search(line):
            d[(int(m[1]), m[2], m[3])].append((int(m[6]), m[7], m[8], int(m[5])))
        elif m := S.search(line):
            sums[(int(m[1]), m[2], m[3])] = tuple(int(x) for x in m.groups()[3:])
    if not done:
        problems.append(f"{p}: no P6DONE (truncated run)")
    if missing := {*MUST_BE_ZERO, "refused"} - res:
        problems.append(f"{p}: no P6RESULT or it lacks {sorted(missing)}")
    if not d or not set(d) <= set(sums):
        problems.append(f"{p}: SP streams and SPSUM lines do not match")
    for k, v in sums.items():
        if v[2] or v[3] or v[1] != len(d.get(k, [])):
            problems.append(
                f"{p}: stream {k} overflow, long window or missing SP lines"
            )
    return d, sums, problems


a, sa, pa = load(sys.argv[1])
b, sb, pb = load(sys.argv[2])
keys = sorted(set(a) | set(b))
same = diff = repdiff = 0
win_a = win_b = bytes_cmp = 0
for k in keys:
    la, lb = a.get(k, []), b.get(k, [])
    if [x[:3] for x in la] == [x[:3] for x in lb]:
        same += 1
        bytes_cmp += sum(x[0] * 2 for x in la)
        if [x[3] for x in la] != [x[3] for x in lb]:
            repdiff += 1
            print("REPDIFF", k, [x[3] for x in la], [x[3] for x in lb])
    else:
        diff += 1
        if diff <= 5:
            print("DIFF", k)
            for i in range(max(len(la), len(lb))):
                xa = la[i] if i < len(la) else None
                xb = lb[i] if i < len(lb) else None
                if xa is None or xb is None or xa[:3] != xb[:3]:
                    print("  ", i, xa, xb)
                    break
    win_a += sa.get(k, (0,))[0]
    win_b += sb.get(k, (0,))[0]
ovf = sum(v[2] + v[3] for v in list(sa.values()) + list(sb.values()))
print(
    f"streams={len(keys)} identical={same} differ={diff} repeat_count_differ={repdiff} windows_a={win_a} windows_b={win_b} "
    f"bytes_compared={bytes_cmp} overflow_or_long={ovf} sums_a={len(sa)} sums_b={len(sb)}"
)


# Second pass: without the IRQ flag polls (0x27, 0x28 reads), whose number depends on loop timing; the repeat counts
# of everything else are kept, summed where dropping a poll joins two equal entries.
def strip(entries: list[tuple[int, str, str, int]]) -> list[tuple[int, str, str, int]]:
    out = []
    for x in entries:
        if x[0] == 2 and x[1][:2] in ("27", "28"):
            continue
        if out and out[-1][:3] == x[:3]:
            out[-1] = (*x[:3], out[-1][3] + x[3])
            continue
        out.append(x)
    return out


d2 = [k for k in keys if strip(a.get(k, [])) != strip(b.get(k, []))]
print("without IRQ flag polls: differ=", len(d2), d2[:5])
fa = {(x[1], x[2]) for v in a.values() for x in v}
fb = {(x[1], x[2]) for v in b.values() for x in v}
print(
    "distinct windows a=",
    len(fa),
    "b=",
    len(fb),
    "only_a=",
    len(fa - fb),
    "only_b=",
    len(fb - fa),
)
ra = {x[1][:2] for v in a.values() for x in v if not int(x[1][:2], 16) & 0x80}
print("registers read:", sorted(ra))
fifo = [x for v in b.values() for x in v if x[1][:2] == "00" and x[0] > 2]
print(
    "fifo burst reads b:", len(fifo), "max_len:", max(x[0] for x in fifo) if fifo else 0
)
for p in pa + pb:
    print("FAIL", p)
print("VERDICT", "FAIL" if pa or pb or d2 else "PASS")
sys.exit(1 if pa or pb or d2 else 0)
