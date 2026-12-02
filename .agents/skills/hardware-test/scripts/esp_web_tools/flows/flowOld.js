// Flow Old: flowB against a device without network state (manifest-c3, e788old).
const B = "__B__";
await page.goto(`http://127.0.0.1:8790/${B}/?m=manifest-c3.json`, { waitUntil: "networkidle0" });
await bridge({ op: "mark", text: `flowOld ${B} start` });
await bridge({ op: "reset" });
const t0 = Date.now();
const T = () => ((Date.now() - t0) / 1000).toFixed(1);
const ev = [];
await sleep(5000);
await openDialog();
await waitFor((s) => s.state === "DASHBOARD" && s.items.includes("Connect to Wi-Fi"), 20000);
await click("Connect to Wi-Fi");
await waitFor((s) => s.hasForm, 30000);
ev.push([T(), "form", `networkState=${JSON.stringify((await snap()).networkState)}`]);
await sleep(4000); // let the scan list fill
await pickSsid(SSID);
await typePw(PW);
let s = await snap();
ev.push([T(), "typed", `selOk=${s.selected === SSID}`, `pwOk=${s.pwLen === PW.length}`]);
for (let i = 0; i < 30; i++) {
  await sleep(1000);
  s = await snap();
  if (!(s.selected === SSID && s.pwLen === PW.length && s.state === "PROVISION")) { ev.push([T(), "LOST", s.state, s.selected === SSID, s.pwLen]); break; }
}
ev.push([T(), "after30s", s.state, `selOk=${s.selected === SSID}`, `pwOk=${s.pwLen === PW.length}`, `focusOnPw=${await page.evaluate(() => document.querySelector("ewt-install-dialog").shadowRoot.activeElement?.getAttribute("name"))}`]);
await shot(`788-${B}-old-typed`);
const tc = Date.now();
await click("Connect");
const w = await waitFor((x) => x.messages.some((m) => /connected/i.test(m)) || x.error.length > 0, 60000, 100, true);
ev.push([T(), w.timeout ? "result TIMEOUT" : "result", `${((Date.now() - tc) / 1000).toFixed(1)}s`, w.s.state, `msg=${w.s.messages.join("|")}`, `err=${w.s.error.join("|")}`, `improv=${w.s.clientState}`]);
await sleep(1000);
await shot(`788-${B}-old-result`);
return ev;
