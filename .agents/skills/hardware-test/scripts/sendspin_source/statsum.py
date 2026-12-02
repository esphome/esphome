"""statsum.py DEVLOG...  mean of the tonegen STAT/CPU lines while streaming (first 'on' sample skipped)."""

import pathlib
import re
import statistics as s
import sys

for f in sys.argv[1:]:
    st, cpu = [], []
    text = pathlib.Path(f).read_text(encoding="utf-8", errors="replace")
    for line in text.splitlines():
        if " STAT on " in line:
            st.append(dict(re.findall(r"(\w+)=(\d+)", line)))
        elif " CPU on" in line:
            cpu.append({k: float(v) for k, v in re.findall(r" (\w+)=([\d.]+)", line)})
    st, cpu = st[1:], cpu[1:]
    if not st:
        print(f, "no samples")
        continue

    def m(k, st=st):
        return s.mean(int(x[k]) for x in st)

    def c(k, cpu=cpu):
        # nan when the task never shows up, not 0 %
        v = [x[k] for x in cpu if k in x]
        return s.mean(v) if v else float("nan")

    print(
        f"{f.split('/')[-1]}: n={len(st)} heap_int={m('heap_int'):.0f} min_int={min(int(x['min_int']) for x in st)} "
        f"avg_loop_us={m('avg_loop_us'):.0f} max_loop_gap_ms={max(int(x['max_loop_gap_us']) for x in st) / 1000:.1f} "
        f"busy0={100 - c('IDLE0'):.1f}% busy1={100 - c('IDLE1'):.1f}% SsSrc={c('SsSrc'):.1f} httpd={c('httpd'):.1f} "
        f"SsProto={c('SsProto'):.1f} wifi={c('wifi'):.1f} tcpip={c('tcpip'):.1f} loopTask={c('loopTask'):.1f} "
        f"cpu_lines_truncated={sum(1 for x in cpu if x.get('truncated'))}"
    )
