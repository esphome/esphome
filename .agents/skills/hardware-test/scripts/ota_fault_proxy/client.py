"""Drive espota2.run_ota() from the tree on PYTHONPATH against the proxy.

Usage: PYTHONPATH=<tree> python client.py PORT IMAGE
env: MAX_REACHED=N sets espota2.EXTRA_UPLOAD_ATTEMPTS_REACHED to N and caps EXTRA_UPLOAD_ATTEMPTS at N
(limits retries for a control run; the client takes the larger of the two once it reaches the device).
Prints timestamped espota2 log lines (DEBUG) and one RESULT line: rc, seconds, error."""

import logging
import os
from pathlib import Path
import sys
import time
import traceback

from esphome import espota2

logging.basicConfig(
    level=logging.DEBUG,
    format="%(asctime)s.%(msecs)03d %(levelname)s %(message)s",
    datefmt="%H:%M:%S",
    stream=sys.stdout,
)
print(f"espota2 from {espota2.__file__}", flush=True)
if (m := os.environ.get("MAX_REACHED")) is not None:
    espota2.EXTRA_UPLOAD_ATTEMPTS_REACHED = int(m)
    espota2.EXTRA_UPLOAD_ATTEMPTS = min(espota2.EXTRA_UPLOAD_ATTEMPTS, int(m))
    print(f"EXTRA_UPLOAD_ATTEMPTS_REACHED overridden to {m}", flush=True)
t = time.monotonic()
rc, err = 0, ""
try:
    r = espota2.run_ota("127.0.0.1", int(sys.argv[1]), None, Path(sys.argv[2]))
    rc = r[0] if isinstance(r, tuple) else r
except Exception as e:  # noqa: BLE001
    traceback.print_exc(file=sys.stdout)
    rc, err = 1, f"{type(e).__name__}: {e}"
print(f"RESULT rc={rc} secs={time.monotonic() - t:.1f} err={err}", flush=True)
