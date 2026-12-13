"""Expose the usb_host_uac TX ring fill (uac_dbg_ring_len) and park count (uac_dbg_parks) for instrument.py.

usage: patch_uac.py BUILD/managed_components/espressif__usb_host_uac

Also fixes the file's CHECKSUMS.json entry so the component manager keeps the edit. Run it after the first compile of
a build directory and again before every rebuild.
"""

import hashlib
import json
from pathlib import Path
import sys

d = Path(sys.argv[1])
src = d / "uac_host.c"
s = src.read_text(encoding="utf-8")


def insert_after(anchor: str, text: str) -> None:
    global s  # noqa: PLW0603
    assert anchor in s, anchor
    s = s.replace(anchor, anchor + text, 1)


if "uac_dbg_ring_len" not in s:
    fn = "static void stream_tx_xfer_submit(usb_transfer_t *out_xfer)\n{"
    assert fn in s, fn
    s = s.replace(
        fn,
        "volatile uint32_t uac_dbg_ring_len = 0;\nvolatile uint32_t uac_dbg_parks = 0;\n\n"
        + fn,
        1,
    )
    insert_after(
        "        data_len = _ring_buffer_get_len(iface->ringbuf);\n",
        "        uac_dbg_ring_len = data_len;\n",
    )
    insert_after(
        "        iface->packet_frac_accum = saved_accum;\n",
        "        uac_dbg_ring_len = data_len;\n        uac_dbg_parks++;\n",
    )
    insert_after(
        "    esp_err_t ret = _ring_buffer_push(iface->ringbuf, data, size, timeout);\n",
        "    if (ret == ESP_OK) {\n        uac_dbg_ring_len = _ring_buffer_get_len(iface->ringbuf);\n    }\n",
    )
    src.write_text(s, encoding="utf-8")
sums = d / "CHECKSUMS.json"
j = json.loads(sums.read_text(encoding="utf-8"))
data = src.read_bytes()
matched = False
for f in j["files"]:
    if f["path"] == "uac_host.c":
        matched = True
        f["size"] = len(data)
        f["hash"] = hashlib.sha256(data).hexdigest()
if not matched:
    sys.exit(
        f"no uac_host.c entry in {sums}; the component manager would revert the edit"
    )
sums.write_text(json.dumps(j), encoding="utf-8")
print("patched", len(data))
