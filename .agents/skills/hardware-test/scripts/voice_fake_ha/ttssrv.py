"""Tiny TTS URL server for fakeha.py. Paths (any suffix after the tag is ignored):
  /ok/<tag>.flac             serve tone.flac at once
  /hold/<secs>/<tag>.flac    accept, wait SECS, then serve tone.flac
  /h404/<secs>/<tag>.flac    accept, wait SECS, then 404
  /hdr/<secs>/<tag>.flac     send 200 headers at once (chunked, like HA's TTS stream), wait SECS, then the body
usage: ttssrv.py PORT WWWDIR LOG (WWWDIR/tone.flac is the audio)
"""

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import sys
import threading
import time

PORT, WWW, LOG = int(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
DATA = (WWW / "tone.flac").read_bytes()
lock = threading.Lock()


def log(msg: str) -> None:
    line = f"{time.time():.3f} {msg}"
    with lock, LOG.open("a", encoding="utf-8") as f:
        f.write(line + "\n")
    print(line, flush=True)


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a) -> None:
        """Quiet: requests are logged by log()."""

    def do_GET(self) -> None:
        p = self.path.strip("/").split("/")
        log(f"REQ {self.path}")
        try:
            if p[0] == "hdr":
                self.send_response(200)
                self.send_header("Content-Type", "audio/flac")
                self.send_header("Transfer-Encoding", "chunked")
                self.end_headers()
                self.wfile.flush()
                log(f"HDR_SENT {self.path}")
                end = time.time() + float(p[1])
                while time.time() < end:
                    time.sleep(0.1)
                self.wfile.write(b"%x\r\n" % len(DATA) + DATA + b"\r\n0\r\n\r\n")
                self.wfile.flush()
                log(f"SENT_BODY {len(DATA)} {self.path}")
                return
            if p[0] in ("hold", "h404"):
                time.sleep(float(p[1]))
                log(f"HOLD_DONE {self.path}")
            if p[0] == "h404":
                self.send_response(404)
                self.send_header("Content-Length", "0")
                self.end_headers()
                log(f"SENT404 {self.path}")
                return
            self.send_response(200)
            self.send_header("Content-Type", "audio/flac")
            self.send_header("Content-Length", str(len(DATA)))
            self.end_headers()
            self.wfile.write(DATA)
            self.wfile.flush()
            log(f"SENT {len(DATA)} {self.path}")
        except Exception as e:  # noqa: BLE001
            log(f"ERR {type(e).__name__} {e} {self.path}")


ThreadingHTTPServer(("0.0.0.0", PORT), H).serve_forever()
