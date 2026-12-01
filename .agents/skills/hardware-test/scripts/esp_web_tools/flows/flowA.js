// Flow A: Wi-Fi form open when Ethernet comes up (e788late: ethernet.enable 120 s after boot, then wifi.disable).
const B = "__B__";
await page.goto(`http://127.0.0.1:8790/${B}/`, { waitUntil: "networkidle0" });
await bridge({ op: "mark", text: `flowA ${B} start` });
await bridge({ op: "reset" });
const t0 = Date.now();
const T = () => ((Date.now() - t0) / 1000).toFixed(1);
const ev = [];
await sleep(5000);
await openDialog();
let w = await waitFor((s) => s.state === "DASHBOARD" && s.items.includes("Connect to Wi-Fi"), 20000);
ev.push([T(), "dashboard", w.s.items.join("|")]);
await click("Connect to Wi-Fi");
w = await waitFor((s) => s.hasForm, 30000);
ev.push([T(), "form", w.s.state, `sel=${w.s.selected ? "set" : w.s.selected}`]);
await sleep(1500);
await shot(`788-${B}-A-form`);
let last = "";
while ((Date.now() - t0) / 1000 < 175) {
  const s = await snap();
  const key = JSON.stringify([s.state, s.items, s.hasForm, s.messages, s.clientState, s.networkState && s.networkState.online]);
  if (key !== last) {
    ev.push([T(), s.state, `form=${s.hasForm}`, `items=${s.items.join("|")}`, `msg=${s.messages.join("|")}`,
      `improv=${s.clientState}`, `online=${s.networkState && s.networkState.online}`, `urls=${s.networkState ? s.networkState.urls.length : "-"}`]);
    last = key;
  }
  await sleep(500);
}
await shot(`788-${B}-A-end`);
return ev;
