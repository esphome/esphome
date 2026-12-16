const fs = await import("node:fs");
const sec = fs.readFileSync("" + (process.env.EWT_SECRETS || "secrets.yaml") + "", "utf8");
const getSec = (k) => {
  const m = sec.match(new RegExp(`^${k}:[ \\t]*(["']?)(.*)\\1[ \\t]*$`, "m"));
  if (!m) throw new Error(`${k} not found in the secrets file`);
  return m[2];
};
const SSID = getSec("wifi_ssid"), PW = getSec("wifi_password");
const pickSsid = async (name) => {
  const sel = (await page.evaluateHandle(() => document.querySelector("ewt-install-dialog").shadowRoot.querySelector("ew-filled-select"))).asElement();
  await sel.click();
  await sleep(600);
  const opt = (await page.evaluateHandle((n) => [...document.querySelector("ewt-install-dialog").shadowRoot.querySelectorAll("ew-select-option")]
    .find((o) => (o.querySelector("[slot=headline]")?.textContent || "").trim() === n), name)).asElement();
  if (opt) {
    await opt.click();
    await sleep(400);
    return "picked";
  }
  // Empty scan (connected device) or hidden network: pick "Join other" so the name field appears, then type it.
  const other = (await page.evaluateHandle(() => [...document.querySelector("ewt-install-dialog").shadowRoot.querySelectorAll("ew-select-option")]
    .find((o) => /^Join other/.test((o.querySelector("[slot=headline]")?.textContent || "").trim())))).asElement();
  if (other) await other.click();
  else await page.keyboard.press("Escape");
  await sleep(300);
  const nameField = (await page.evaluateHandle(() => document.querySelector("ewt-install-dialog").shadowRoot.querySelector("ew-filled-text-field[name=ssid]"))).asElement();
  if (!nameField) throw new Error("ssid not in list and no name field");
  await nameField.click();
  await page.keyboard.type(name, { delay: 20 });
  return "typed";
};
const typePw = async (pw) => {
  const f = (await page.evaluateHandle(() => document.querySelector("ewt-install-dialog").shadowRoot.querySelector("ew-filled-text-field[name=password]"))).asElement();
  await f.click();
  await sleep(200);
  const mod = process.platform === "darwin" ? "Meta" : "Control";
  await page.keyboard.down(mod); await page.keyboard.press("KeyA"); await page.keyboard.up(mod);
  await page.keyboard.press("Backspace");
  await page.keyboard.type(pw, { delay: 20 });
};
