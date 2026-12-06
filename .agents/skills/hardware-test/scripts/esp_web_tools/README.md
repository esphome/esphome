# esp-web-tools in a real browser against a real board

Drives the esp-web-tools install dialog in an installed Google Chrome (puppeteer-core, isolated profile, no browser
download) with `navigator.serial` replaced by a fake that talks to a real board through a WebSocket bridge. There is no
native port chooser and no user Chrome profile. Install, Improv provisioning, the dashboard and logs all go through the
real UI code; flashing works too (esptool-js through the fake, USB Serial/JTAG reset included).

- `serial_ws_bridge.py PORT [--ws-port 8765] [--log F] [--raw F] [--watch REGEX]`: pyserial <-> WebSocket. Opens the
  port once (DTR and RTS low; a C3 or S3 resets once on open) and keeps it; the page's `open()` and `close()` only
  attach. JSON control frames: `open {baud}`, `close`, `signals {dtr,rts,brk}`, `reset` (a DTR edge then an RTS pulse:
  needed on macOS, where a lone RTS change does not reset a USB Serial/JTAG chip) and `mark {text}`. The log has
  timestamps, Improv frame summaries (type, command and length, no payloads, so no credentials) and device lines that
  match `--watch`. Reopens the port if it vanishes. Accepts only pages served from 127.0.0.1 or localhost. Run it with
  a checkout's venv python (pyserial and websockets 15 or later).
- `fake_web_serial.js`: injected before page load. `navigator.serial.requestPort()` and `getPorts()` return one fake
  port whose `open`, `close`, `readable`, `writable`, `setSignals`, `getSignals`, `getInfo` and `forget` behave like Web
  Serial (a cancelled readable is replaced on the next access while open). `getInfo()` reports 303a:1001 so esptool-js
  picks the USB-JTAG reset; set `window.__FAKE_SERIAL__ = {url, usbVendorId, usbProductId}` first for another bridge or
  chip. `window.__fakePort._bridge({op: "reset"})` reaches the bridge from tests.
- `drv.mjs --url U --bridge WS --ctl PORT --profile DIR [--headless false] [--chrome PATH]`: long-running Chrome with
  the fake and in-page helpers (`window.__ewt.snap()` walks the dialog's shadow root: state, title, visible list rows,
  page messages, progress, `p.error`, buttons, form, selected network, password length, Improv client state and network
  state). `curl --data-binary @file.js 127.0.0.1:PORT/eval` runs the file as an async function body with `page`,
  `snap`, `click(text)`, `openDialog`, `waitFor(fn, ms)`, `shot(name)`, `bridge(obj)` and `sleep`; `/quit` closes
  Chrome. `waitFor` throws on timeout; a 4th argument `true` returns `{timeout: true}` instead. Only POSTs without
  an Origin header run, so browser pages cannot reach it. The browser console goes to `logs/console-PORT.log`. Needs
  `npm i --no-save puppeteer-core` (with `PUPPETEER_SKIP_DOWNLOAD=1`) next to it. One driver per board, each with its
  own profile directory.
- `wifi_helpers.js`: prepend to a flow. Reads `wifi_ssid` and `wifi_password` from `$EWT_SECRETS` (never printed);
  `pickSsid(name)` clicks the select and falls back to "Join other" plus typing when the scan is empty (always the case
  on a device that is already connected); `typePw(pw)` types real keystrokes.
- `measure.js`: row height, icon and text offsets of every dashboard list row and the title's `white-space` (#789).
- `flows/flowA.js`: Wi-Fi form open, then Ethernet comes up (`e788late`); logs every dialog change for 175 s. Replace
  `__B__` with the build directory in every flow.
- `flows/flowB.js`: no cable: pick the network, type the password, hold 30 s while it polls, check both are kept,
  Connect, time the result.
- `flows/flowC.js`: erase and install the manifest firmware through the dialog (erase checkbox, Next, Install), then
  Next; logs where Next lands.
- `flows/flowOld.js`: flowB against a device without network state (`manifest-c3`, `e788old`).
- `flows/flow787.js`: fresh wrong, fresh right, Change Wi-Fi right and Change Wi-Fi wrong (watched for 130 s), timing
  each Connect to its error or success.
- `fw/`: device configs. `common.yaml` wipes the preferences on every boot when `wipe` is true, so a bridge `reset`
  gives an unprovisioned device. `s3eth-base.yaml` (Waveshare ESP32-S3-ETH, W5500) runs `ethernet.enable` after
  `eth_delay_s` and `wifi.disable` once Ethernet is up, standing in for a device that reboots onto Ethernet when the
  cable goes in. `e788late` (Ethernet 120 s after boot), `e788boot` (Ethernet at boot, the install image), `e787c3`,
  `e788old` (ESPHome 2026.8.2, without GET_NETWORK_STATE).

Setup:

1. `git clone https://github.com/esphome/esp-web-tools`, `git worktree add` per head, `npm ci --ignore-scripts` once
   and symlink `node_modules` into the other worktrees (same lockfile), then `bash script/build` in each (`dist/web`).
2. `www/<build>/index.html` loads `./web/install-button.js` (a symlink to that worktree's `dist/web`) with
   `<esp-web-install-button manifest=...>`; manifests and factory images sit next to it, served by
   `python -m http.server 8790 --bind 127.0.0.1` (localhost is a secure context, so the Web Serial code paths run).
3. One bridge per board, one driver per bridge, then the flows through curl. Run long flows with curl in the background
   and poll.

Facts:

- Network state (Improv RPC 7) first shipped in ESPHome 2026.9.0 (#17598); 2026.8.2 answers it with UNKNOWN_RPC, so it
  is the "device without network state" control. 2026.8.2 needs its own ESP-IDF install
  (`ESPHOME_ESP_IDF_PREFIX=<dir>`, 2.7 GB): the shared cache's IDF 5.5.5 environment has esptool 4.13 and its check
  fails.
- A device that is connected answers a scan with an empty list; the form then shows "Join other" and a name field.
- Erase and install of a 700 KB image through the fake on the S3: erase about 38 s, write about 6 s, Improv back 2.5 s
  after the reset.
- W5500 on the S3-ETH: link plus DHCP takes 3 to 11 s after `ethernet.enable` or boot.
