// Flow C: Erase + install e788boot (Ethernet at boot, Wi-Fi off once it is up) through the dialog, then Next.
const B = "__B__";
await page.goto(`http://127.0.0.1:8790/${B}/?m=manifest-s3.json`, { waitUntil: "networkidle0" });
await bridge({ op: "mark", text: `flowC ${B} start` });
const t0 = Date.now();
const T = () => ((Date.now() - t0) / 1000).toFixed(1);
await openDialog();
await waitFor((s) => s.state === "DASHBOARD" && s.items.includes("Install"), 20000);
await click("Install");
await waitFor((s) => s.state === "ASK_ERASE", 10000);
const cb = (await page.evaluateHandle(() => document.querySelector("ewt-install-dialog").shadowRoot.querySelector("ew-checkbox"))).asElement();
await cb.click();
await sleep(300);
ev.push([T(), "erase checked", await page.evaluate(() => document.querySelector("ewt-install-dialog").shadowRoot.querySelector("ew-checkbox").checked)]);
await click("Next");
await waitFor((s) => s.buttons.includes("Install"), 10000);
await click("Install");
ev.push([T(), "install confirmed"]);
let last = "", ended = false;
const deadline = Date.now() + 300000;
while (Date.now() < deadline) {
  const s = await snap();
  const k = JSON.stringify([s.state, s.progress.map(p => p.replace(/\d+%/, "")), s.messages]);
  if (k !== last) { ev.push([T(), s.state, `prog=${s.progress.join("|").slice(0, 60)}`, `msg=${s.messages.join("|")}`]); last = k; }
  if (s.messages.some((m) => /complete|failed/i.test(m)) || s.state === "ERROR" || s.error.length) { ended = true; break; }
  await sleep(500);
}
if (!ended) ev.push([T(), "install TIMEOUT after 300 s"]);
let s = await snap();
ev.push([T(), "after install", s.state, `msg=${s.messages.join("|")}`, `buttons=${s.buttons.join("|")}`, `improv=${s.clientState}`, `online=${s.networkState && s.networkState.online}`]);
await shot(`788-${B}-C-complete`);
if (!ended || s.state === "ERROR" || s.error.length || s.messages.some((m) => /failed/i.test(m))) return ev;
await click("Next");
const tn = Date.now();
let lastK = "";
while (Date.now() - tn < 20000) {
  s = await snap();
  const k = JSON.stringify([s.state, s.items, s.hasForm, s.messages, s.clientState]);
  if (k !== lastK) { ev.push([T(), "after Next", s.state, `form=${s.hasForm}`, `items=${s.items.join("|")}`, `msg=${s.messages.join("|")}`, `improv=${s.clientState}`, `online=${s.networkState && s.networkState.online}`]); lastK = k; }
  await sleep(250);
}
await shot(`788-${B}-C-afterNext`);
return ev;
