# online_image

## online_image stalled downloads (#20594)

One classic ESP32, both frameworks (the ESP32 Arduino build also uses `http_request_idf.cpp`). The host
serves the images: `scripts/online_image/make_images.py <www>` writes 16x16 BMP/PNG/JPEG/QOI plus an 8 bit
palette BMP with a 1078 byte header; `scripts/online_image/oi_server.py <www> 8765 <log>` answers one
misbehaviour per path name (`ok`, `truncated`, `large_header`, `empty`, `stall` holds the socket 40 s,
`closed_early`, `slow` pauses 2.5 s, `chunked`, `chunked_cut`, `noclen`, `huge` claims 20 MB) with an ETag
and a 304 on If-None-Match. `templates/online-image-dut.yaml` has two AUTO-format images (default and
256 byte buffer), API actions `fetch`/`fetch_small` (set_url with `update: false`, then component.update)
and `refetch`/`refetch_small` (component.update only, keeps the cache headers), and a restart button.
`scripts/online_image/drive.py <device ip> <api key> <capture> http://<host ip>:8765 pr|base` runs the
case list over aioesphomeapi and judges each from the serial capture. ESP-IDF facts: a stalled server
ends with `Error downloading image: -28679` (EAGAIN) after the transport timeout, an early close with
`-1`, both before and after the PR; a body without Content-Length and without chunking reads as complete
(Size: 0) and finishes. A build without the fix hangs on the truncated, oversized header, empty, chunked PNG
and cut chunked cases and every later update logs `Image already being updated.`, so a baseline run needs
a reboot per group, the driver's 45 s cap per case, and an outer `timeout` that covers the whole list.
A case expected as `any` passes on `finished` or `error`, never on no outcome.

## PNG decode time limit (#21364, #21391)

The same server also serves any plain file in its www directory by name (404 for a missing file or a path
outside it). `scripts/online_image/make_big_pngs.py <www>` (after `make_images.py`) writes a 320x240 gradient (618 B, also as `ok.png` so the misbehaviour cases carry a
real multi-row PNG), a flat 640x480 PNG (1.6 KB for 307200 pixels), 231 KB of noise and a JPEG. The device is
`templates/online-image-dut.yaml` with `type: BINARY` on the main image (a 640x480 RGB565 does not fit a classic
ESP32 without PSRAM) and `debug` loop time and heap sensors at 2 s; the 256 byte buffer image stays RGB565, so do
not point big images at it (out of memory on every build). `scripts/online_image/pngdrive.py HOST KEY LOGFILE
BASEURL LABEL` (default case set `png`; `CASES=short` for the six case list) calls the actions, waits for the
finished or error line and reports the case time, the highest loop time and the lowest free heap. The per pass `online_image.image took a long time` values come from
the serial capture and only print on a new maximum, so read the first fetch of each image. The pass that decodes a
whole buffer is the decoder cost (before the change 510 ms gradient and 1980 ms flat, after it 77 and 140 ms); for
the noisy PNG the longest pass is the blocking 64 KB read on both builds (0.7 to 3.7 s). Alternate PR, base, PR
for a timing claim.

For a replacement PR, compare against the parent PR head, not dev. `CASES=noise` fetches the noisy PNG three times
(run it right after a boot, alternating builds); `CASES=end` runs flat and gradient as plain, `noclen_`, `chunked_`,
`half_` and `stall_` through the prefixed server cases below.

## JPEG decoded as it downloads (#21342)

`oi_server.py` serves prefixed cases on any file: `half_<file>` (first half, matching Content-Length),
`noclen_<file>` (close delimited), `chunked_<file>` (1 KB chunks), `stall_<file>` (a third, then the socket held
40 s). `scripts/online_image/make_jpegs.py <www>` writes noise, gradient, 12 KB EXIF and progressive JPEGs. Device:
`templates/online-image-dut.yaml` with `type: BINARY` on both entities and `buffer_size: 4096` on the second;
`CASES=jpeg scripts/online_image/pngdrive.py HOST KEY LOGFILE BASEURL LABEL` runs the JPEG list; every case set
prints case time, highest loop time and lowest free heap. Before the change a JPEG needs a contiguous block of its file size (233 KB never
allocates on a classic ESP32, and after a few failures 69 KB does not either until a reboot); after it the 64 KB
buffer stays 64 KB and 4 KB is enough for a baseline JPEG. The first pass still reads up to `buffer_size` in one
blocking read, so the 64 KB entity blocks 1.7 to 4 s and the 4 KB one 272 ms at most; judge the decode budget on
the small buffer entity. Already on dev: a JPEG without Content-Length (plain or chunked) ends with `Could not open
image for decoding: 4` then `Invalid type`.

## BMP and QOI decode time limit (#21392)

Use a wired board (`templates/online-image-s3-eth-dut.yaml`: Waveshare ESP32-S3-ETH, W5500, PSRAM, `type: RGB565`)
rather than a classic ESP32 on Wi-Fi: with a weak link the reads block up to the 4.5 s timeout and the per case loop
numbers are noise. `scripts/online_image/make_bmp_qoi.py <www>` writes 1 bit BMP 640x480, 8 and 24 bit BMP 320x240,
QOI 640x480 one colour (all runs) and checkerboard, QOI 320x240 gradient and noise. `pngdrive.py` with
`CASES=bmpqoi` runs each as plain, `noclen_`, `chunked_`, `half_` plus stalls. The `loop_time` sensor sits at 75
to 160 ms even for a 16x16 image, so for decode passes use `scripts/online_image/firstpass.py HOST KEY BASEURL
LABEL IMAGE...`: it reboots the device before each fetch and reports that fetch's `took a long time` maximum. A
`half_` file with matching Content-Length reports `download finished` with "not caching it" on dev too.

## Non-blocking requests, URL switches and validators (#23629)

`scripts/online_image/nonblocking/`: `main.yaml` (classic ESP32, three PNG images with 4 KB buffers built from
`image.yaml`: a and b manual, c every 5 s once the `periodic` action resumes it) and `heap1.yaml` (image a only).
Each image logs `OIS` on start and `OIF` (cached flag, pixel (0,0), longest loop gap since the last end) or `OIE` on
error; API actions `seturl` and `upd` take an image index. `mkimg.py www` writes `c<i>.png` with a distinct colour in
the top left corner (mapped in `colors.json`) and a 160x120 `big.png`. `oidrive.py DEVICE HOST_IP LABEL FLOW` serves
`www` on port 8765 (path tokens `h<ms>` delay the headers, `b<ms>` spread the body, `rnd` picks both at random; each
file has its own ETag and Last-Modified and gets a 304) and runs one flow: `func` (headers 1.5 s late, headers past the
4.5 s timeout, one or three switches while a request waits for headers or downloads, switching back to the URL in
flight, `update()` after a switch must send the new file's validators, 404, refused port, unreachable address, two
images at once), `per` (30 s of the periodic image; give it its own `run.sh` call, as after `func` the third PNG
decoder does not fit), `heap1`/`heap3` (heap after rounds of long URLs) or `soak` (random switches on two images for
`MINUTES`, then one last switch per image to a small file). Each case prints a JSON line: `shown` against `expect`
(`ok`; the timeout, 404, refused and unreachable cases need an `OIE` and no finish, every other case fails on an `OIE`
(a superseded request still finishes), the `update()` repeats need a 304, no case may leak validators, leave a request
open when it settles or stall the server's write for 10 s, or log an `OIS`, `OIF` or `OIE` for an image it does not
drive), the longest loop gap (the 1.5 s header, pending and download cases fail over `GAP_LIMIT_MS`, default 100), `already` (`Image already being updated`), `next` (`URL changed during an update`) and `leaks` (a request that
carried another file's validators).
The soak fails when its longest gap is over `GAP_LIMIT_MS`. Dev blocks the loop for the whole header wait by design, so
a dev baseline run sets `GAP_LIMIT_MS=0`. The heap flows fail on a missing `before` reading and when free heap after
the last round is more than `HEAP_TOL` bytes (default 2048) below round 1; rounds 2 to 4 set the same URLs again.
`run.sh NAME FLOW...` (env `TREE`, `PORT`, `HOST_IP`, `GAP_LIMIT_MS`, `HEAP_TOL`; names starting `oih` build `heap1.yaml`) compiles and flashes over
serial, captures the whole run into `out-NAME/`, counts resets, boots and panics, and exits 1 when a case, a `FAIL` line
(two images not showing c24/c25, a periodic run with fewer than 4 finishes after the enable or an `OIE`, a heap round
with a download that did not finish, an `OIE` or no `HEAP` line, an unexpected exception in the test server), a soak
image's final switch did not finish on its file, a soak `OIE` came from a fetch other than `big.png`, a validator check
failed, or the serial log shows a panic or anything but the one `rst:0x` and the one boot from `--reset`; `win.py out-NAME/serial.txt` gives the
longest `took a long time` per switch. Each flow's timeout is `MIN`*60+600 s (at least 1200 s).

- Without `buffer_size`, online_image allocates 64 KB per image, so three images do not fit a classic ESP32 without
  PSRAM. With 4 KB buffers a third PNG decoder still fails to allocate (PNGLE) while two others hold theirs, and a
  160x120 RGB565 image (38400 B) fails once the heap is fragmented (largest block 22 to 30 KB), on dev too.
- On dev the wait for the headers blocks the loop; after about 6 min of random switching the device reset the API
  connection (no reboot).
- An API action variable named `on` is parsed by YAML as a boolean; use another name.
