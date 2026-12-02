// Long-running browser driver: installed Chrome via puppeteer-core with an
// isolated profile, the fake Web Serial injected before every page load, and a
// tiny HTTP control port so a test can be stepped from the shell:
//   node drv.mjs --url http://127.0.0.1:8790/pr788/ --bridge ws://127.0.0.1:8765 --ctl 8799 --profile DIR
//   curl -s --data-binary 'return await snap()' 127.0.0.1:8799/eval
// Requests with an Origin header (any browser page) or a non-local Host are refused.
// The posted text is the body of an async function(page, h) where h has the
// helpers below; snap(), click(text), etc. are also in scope. A flow pushes to ev, which an error reply includes.
import http from "node:http";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import puppeteer from "puppeteer-core";

const here = path.dirname(fileURLToPath(import.meta.url));
const arg = (k, d) => {
  const i = process.argv.indexOf(`--${k}`);
  return i > 0 ? process.argv[i + 1] : d;
};
const URL = arg("url");
const BRIDGE = arg("bridge", "ws://127.0.0.1:8765");
const CTL = +arg("ctl", "8799");
const PROFILE = arg("profile", path.join(here, "chrome-profile"));
const PID = arg("usb-pid", "4097"); // 0x1001 USB Serial/JTAG
const CHROME = arg("chrome", "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome");
const HEADLESS = arg("headless", "true") !== "false";

const fake = fs.readFileSync(path.join(here, "fake_web_serial.js"), "utf8");

// In-page helpers (all shadow roots are walked).
const helpers = `
window.__ewt = (() => {
  const all = (root = document, out = []) => {
    for (const el of root.querySelectorAll("*")) {
      out.push(el);
      if (el.shadowRoot) all(el.shadowRoot, out);
    }
    return out;
  };
  const txt = (el) => (el.innerText ?? el.textContent ?? "").replace(/\\s+/g, " ").trim();
  const dlg = () => document.querySelector("ewt-install-dialog");
  const visible = (el) => { const r = el.getBoundingClientRect(); return r.width > 0 && r.height > 0; };
  const snap = () => {
    const d = dlg();
    if (!d) return { dialog: false };
    const sr = d.shadowRoot;
    const q = (s) => [...sr.querySelectorAll(s)];
    const head = sr.querySelector('ew-dialog > div[slot="headline"]');
    const pw = sr.querySelector('ew-filled-text-field[name=password]');
    const sel = sr.querySelector('ew-filled-select');
    const name = sr.querySelector('ew-filled-text-field[name=ssid]');  // "Join other" field
    return {
      state: d.getAttribute("state"),
      title: head ? txt(head) : null,
      items: q("ew-list-item").filter(visible).map((i) => txt(i.querySelector('[slot=headline]') || i)),
      messages: q("ewt-page-message").map((m) => m.label?.strings ? txt(m.shadowRoot || m) : (m.label ?? txt(m))),
      progress: q("ewt-page-progress").map((p) => txt(p.shadowRoot || p) || p.label),
      error: q("p.error").map(txt),
      buttons: q("ew-text-button").map(txt),
      hasForm: !!sel || !!pw,
      selected: name ? name.value : sel ? sel.value : undefined,
      pwLen: pw ? pw.value.length : undefined,
      clientState: d._client ? d._client.state : d._client,
      networkState: d._client ? d._client.networkState : undefined,
      clientError: d._client ? d._client.error : undefined,
    };
  };
  const find = (text) => {
    const d = dlg();
    const root = d ? d.shadowRoot : document;
    const cands = [...root.querySelectorAll("ew-list-item, ew-text-button, ew-select-option, button")];
    return cands.find((c) => txt(c) === text && visible(c)) || cands.find((c) => txt(c).includes(text) && visible(c));
  };
  return { all, txt, dlg, snap, find };
})();
`;

const browser = await puppeteer.launch({
  executablePath: CHROME,
  headless: HEADLESS,
  userDataDir: PROFILE,
  defaultViewport: { width: 1000, height: 900 },
  args: ["--no-first-run", "--no-default-browser-check", "--disable-extensions"],
});
const page = (await browser.pages())[0] || (await browser.newPage());
fs.mkdirSync(path.join(here, "logs"), { recursive: true });
const consoleLog = fs.createWriteStream(path.join(here, "logs", `console-${CTL}.log`), { flags: "a" });
const t0 = Date.now();
const stamp = () => `${new Date().toISOString().slice(11, 23)} +${((Date.now() - t0) / 1000).toFixed(3)}`;
page.on("console", (m) => consoleLog.write(`${stamp()} ${m.type()} ${m.text()}\n`));
page.on("pageerror", (e) => consoleLog.write(`${stamp()} PAGEERROR ${e.message}\n`));
await page.evaluateOnNewDocument(
  `window.__FAKE_SERIAL__ = {url: ${JSON.stringify(BRIDGE)}, usbVendorId: 0x303a, usbProductId: ${PID}};\n` + fake + helpers,
);
if (URL) await page.goto(URL, { waitUntil: "networkidle0" });

const h = {
  page,
  snap: () => page.evaluate(() => window.__ewt.snap()),
  // Real mouse click on the element whose text matches.
  click: async (text) => {
    const el = await page.evaluateHandle((t) => window.__ewt.find(t), text);
    const e = el.asElement();
    if (!e) throw new Error(`no element "${text}"`);
    await e.click();
    return `clicked ${text}`;
  },
  openDialog: async () => {
    const b = await page.evaluateHandle(() => document.querySelector("esp-web-install-button").shadowRoot.querySelector("button"));
    await b.asElement().click();
    return "opened";
  },
  // Throws on timeout unless soft is set; a soft timeout returns {timeout: true} for the flow to log.
  waitFor: async (fn, timeoutMs = 60000, everyMs = 200, soft = false) => {
    const start = Date.now();
    while (Date.now() - start < timeoutMs) {
      const s = await h.snap();
      if (fn(s)) return { ms: Date.now() - start, s };
      await new Promise((r) => setTimeout(r, everyMs));
    }
    const s = await h.snap();
    if (!soft) throw new Error(`waitFor timed out after ${timeoutMs} ms in state ${s.state}`);
    return { timeout: true, ms: Date.now() - start, s };
  },
  shot: async (name) => {
    const p = path.join(here, "shots", name + ".png");
    fs.mkdirSync(path.dirname(p), { recursive: true });
    await page.screenshot({ path: p });
    return p;
  },
  bridge: (obj) => page.evaluate((o) => window.__fakePort._bridge(o), obj),
  sleep: (ms) => new Promise((r) => setTimeout(r, ms)),
};

http
  .createServer((req, res) => {
    let body = "";
    req.on("data", (c) => (body += c));
    req.on("end", async () => {
      const local = /^(127\.0\.0\.1|localhost)(:\d+)?$/.test(req.headers.host || "");
      if (req.headers.origin !== undefined || !local || req.method !== "POST" || !["/eval", "/quit"].includes(req.url)) {
        res.statusCode = 403;
        res.end("forbidden\n");
        return;
      }
      const ev = [];
      try {
        if (req.url === "/quit") {
          res.end("bye\n");
          await browser.close();
          process.exit(0);
        }
        const fn = new Function(
          "h",
          `const {page, snap, click, openDialog, waitFor, shot, bridge, sleep, ev} = h; return (async () => { ${body} })();`,
        );
        const r = await fn({ ...h, ev });
        res.end(JSON.stringify(r, null, 1) + "\n");
      } catch (e) {
        res.statusCode = 500;
        res.end(`ERR ${e.stack || e}\nev so far: ${JSON.stringify(ev)}\n`);
      }
    });
  })
  .listen(CTL, "127.0.0.1", () => console.log(`driver ctl on ${CTL}`));
