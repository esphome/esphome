const m = await page.evaluate(() => {
  const d = document.querySelector("ewt-install-dialog"); const sr = d.shadowRoot;
  const rows = [...sr.querySelectorAll("ew-list-item")].map((it) => {
    const r = it.getBoundingClientRect();
    const head = it.querySelector('[slot=headline]') || it;
    const icon = it.querySelector('[slot=start]') || it.querySelector('svg');
    const hr = head.getBoundingClientRect();
    // Rendered text box: range over the text nodes, ignoring the empty first line.
    const rg = document.createRange(); rg.selectNodeContents(head);
    const rects = [...rg.getClientRects()].filter(x => x.width > 0);
    const tr = rects.length ? rects[0] : hr;
    const ir = icon ? icon.getBoundingClientRect() : null;
    const cs = getComputedStyle(head);
    return { text: head.innerText.trim(), rowH: Math.round(r.height), headH: Math.round(hr.height),
      textTop: +(tr.top - r.top).toFixed(1), iconTop: ir ? +(ir.top - r.top).toFixed(1) : null,
      textMidMinusIconMid: ir ? +(((tr.top + tr.bottom) / 2) - ((ir.top + ir.bottom) / 2)).toFixed(1) : null,
      ws: cs.whiteSpace };
  });
  const t = sr.querySelector('ew-dialog > div[slot="headline"]');
  return { rows, title: t ? { text: t.innerText, ws: getComputedStyle(t).whiteSpace } : null };
});
return m;
