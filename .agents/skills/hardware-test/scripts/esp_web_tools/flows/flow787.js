// #787: fresh wrong, fresh right, Change Wi-Fi right, Change Wi-Fi wrong, timing each provision.
const B = "__B__";
const WRONG = "wrongpass-" + "x".repeat(8);
await page.goto(`http://127.0.0.1:8790/${B}/?m=manifest-c3.json`, { waitUntil: "networkidle0" });
await bridge({ op: "mark", text: `flow787 ${B} start` });
await bridge({ op: "reset" });
const t0 = Date.now();
const T = () => ((Date.now() - t0) / 1000).toFixed(1);
const ev = [];
await sleep(6000);
await openDialog();
const toForm = async (label) => {
  await waitFor((s) => s.state === "DASHBOARD" && s.items.includes(label), 20000);
  await click(label);
  await waitFor((s) => s.hasForm, 30000);
  await sleep(4000);
  ev.push([T(), label, "network", await pickSsid(SSID)]);
};
const attempt = async (tag, pw, watchMs) => {
  await typePw(pw);
  await bridge({ op: "mark", text: `${B} ${tag} connect` });
  const tc = Date.now();
  await click("Connect");
  const seen = [];
  let last = "", done = null;
  while (Date.now() - tc < watchMs) {
    const s = await snap();
    const k = JSON.stringify([s.state, s.progress, s.error, s.messages, s.hasForm]);
    if (k !== last) {
      seen.push([((Date.now() - tc) / 1000).toFixed(1), s.state, `prog=${s.progress.join("|")}`, `err=${s.error.join("|")}`, `msg=${s.messages.join("|")}`, `form=${s.hasForm}`, `improv=${s.clientState}`]);
      last = k;
      if (!done && (s.error.length || s.messages.some((m) => /connected/i.test(m)))) done = ((Date.now() - tc) / 1000).toFixed(1);
    }
    await sleep(200);
  }
  ev.push([T(), tag, `result_at=${done}`]);
  for (const x of seen) ev.push(["   ", ...x]);
  await shot(`787-${B}-${tag}`);
};
await toForm("Connect to Wi-Fi");
await attempt("fresh-wrong", WRONG, 45000);
await attempt("fresh-right", PW, 20000);
await click("Skip");
await toForm("Change Wi-Fi");
await attempt("change-right", PW, 20000);
await click("Continue");
await toForm("Change Wi-Fi");
await attempt("change-wrong", WRONG, 130000);
let s = await snap();
ev.push([T(), "after change-wrong", s.state, `form=${s.hasForm}`, `improv=${s.clientState}`, `items=${s.items.join("|")}`]);
await shot(`787-${B}-end`);
return ev;
