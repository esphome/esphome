"""ana.py A B [TOL]: compare two runs (NAME-ser.txt next to this file): raw frames per MARK (split frames joined, gaps
over 9 ms dropped, timings within TOL us) and every climate state line per MARK, then each climate's state sequence.
Exits 1 on a run without MARK DONE or raw frames, a frame mismatch or a differing sequence."""

import pathlib
import re
import sys

HERE = pathlib.Path(__file__).parent


def parse(n):
    marks = {0: {"text": "boot", "frames": [], "st": []}}
    cur = 0
    buf = None
    text = (HERE / f"{n}-ser.txt").read_text(encoding="utf-8", errors="replace")
    for line in text.splitlines():
        if "[partial]" in line:
            continue
        m = re.search(r"MARK (\d+) (.*)$", line)
        if m:
            if buf is not None:
                marks[cur]["frames"].append(buf)
                buf = None
            cur = int(m[1])
            marks[cur] = {"text": m[2], "frames": [], "st": []}
            continue
        m = re.search(r"\[remote\.raw(?::\d+)?\]: ?(.*)$", line)
        if m:
            body = m[1]
            if body.startswith("Received Raw:"):
                if buf is not None:
                    marks[cur]["frames"].append(buf)
                buf = [
                    int(x)
                    for x in body[13:].replace(" ", "").strip(",").split(",")
                    if x
                ]
            elif buf is not None:
                buf += [
                    int(x) for x in body.replace(" ", "").strip(",").split(",") if x
                ]
            continue
        if buf is not None and "[" in line:
            marks[cur]["frames"].append(buf)
            buf = None
        m = re.search(r"\[st(?::\d+)?\]: (.*)$", line)
        if m:
            marks[cur]["st"].append(m[1])
    if buf is not None:
        marks[cur]["frames"].append(buf)
    return marks


a, b = parse(sys.argv[1]), parse(sys.argv[2])
tol = int(sys.argv[3]) if len(sys.argv) > 3 else 0
nf = ni = bad_f = bad_s = mx = 0
incomplete = False
for n, m in ((sys.argv[1], a), (sys.argv[2], b)):
    # an interrupted run or a dead loopback must not compare as equal to another one
    if m[max(m)]["text"] != "DONE" or not any(m[k]["frames"] for k in m if k):
        print(f"{n}: incomplete run (no MARK DONE or no raw frames)")
        incomplete = True
for k in sorted(set(a) | set(b)):
    ma, mb = a.get(k), b.get(k)
    if not ma or not mb:
        print("missing mark", k, ma and ma["text"], mb and mb["text"])
        bad_f += 1
        continue
    if ma["text"] != mb["text"]:
        print("mark text differs", k)
        bad_f += 1
    if k == 0:
        continue  # boot: restored state from the previous image, before the fixed-state prelude
    # a receiver splits a frame where a gap is close to its idle time; join and drop the gaps
    fa = [[v for f in ma["frames"] for v in f if v > -9000]]
    fb = [[v for f in mb["frames"] for v in f if v > -9000]]
    for i, (p, q) in enumerate(zip(fa, fb, strict=True)):
        nf += 1
        if len(p) != len(q):
            print(f"MARK {k} {ma['text']} frame {i}: length {len(p)} vs {len(q)}")
            bad_f += 1
            continue
        for j, (u, v) in enumerate(zip(p, q, strict=True)):
            ni += 1
            if (u > 0) != (v > 0) or abs(u - v) > tol:
                print(f"MARK {k} {ma['text']} frame {i} item {j}: {u} vs {v}")
                bad_f += 1
                break
            mx = max(mx, abs(u - v))
    if ma["st"] != mb["st"]:
        bad_s += 1
        print(f"MARK {k} {ma['text']} states differ:\n  A {ma['st']}\n  B {mb['st']}")
nst = sum(len(m["st"]) for k, m in a.items() if k)
print(
    f"marks {len(a)}/{len(b)} frames {nf} items {ni} frame_mismatch {bad_f} max_dev {mx} state_lines {nst} state_mismatch {bad_s}"
)


# per climate, the whole sequence of published states in order (a publish can land after the next MARK line)
def seqs(m):
    d = {}
    for k in sorted(m):
        if k:
            for s in m[k]["st"]:
                d.setdefault(s.split(" mode=")[0], []).append(s)
    return d


sa, sb = seqs(a), seqs(b)
differ = False
for name in sorted(set(sa) | set(sb)):
    p, q = sa.get(name, []), sb.get(name, [])
    same = p == q
    differ |= not same
    print(f"seq {name}: {len(p)} vs {len(q)} {'identical' if same else 'DIFFER'}")
    if not same:
        for i, (u, v) in enumerate(zip(p, q, strict=False)):
            if u != v:
                print("   first diff at", i, u, "|", v)
                break
sys.exit(1 if incomplete or bad_f or differ else 0)
