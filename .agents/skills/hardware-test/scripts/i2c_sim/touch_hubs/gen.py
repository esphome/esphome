"""Write binary_sensors.yaml for touch.yaml: one logged binary sensor per tracked channel, key and card."""

from pathlib import Path

sens: list[str] = []


def bs(platform: str, hubkey: str, hubid: str, ident: str, extra: str) -> None:
    sens.append(
        f"""  - platform: {platform}
    {hubkey}: {hubid}
    id: {ident}
{extra}    on_state:
      - lambda: 'ESP_LOGI("ev", "{ident} %d", x);'
"""
    )


for c in (0, 3, 7):
    bs("cap1188", "cap1188_id", "cap", f"cap_{c}", f"    channel: {c}\n")
for c in (0, 5, 11):
    bs("mpr121", "mpr121_id", "mpr", f"mpr_{c}", f"    channel: {c}\n")
for c in (0, 8, 15):
    bs("ttp229_lsf", "ttp229_id", "lsf", f"lsf_{c}", f"    channel: {c}\n")
for c in (0, 8, 15):
    bs("ttp229_bsf", "ttp229_id", "bsf", f"bsf_{c}", f"    channel: {c}\n")
for r in (0, 1):
    for c in (0, 1):
        bs("sx1509", "sx1509_id", "sx", f"sx_r{r}c{c}", f"    row: {r}\n    col: {c}\n")
bs("rdm6300", "rdm6300_id", "rdm", "card_a", "    uid: 305419896\n")
bs("rdm6300", "rdm6300_id", "rdm", "card_b", "    uid: 703710\n")
Path("binary_sensors.yaml").write_text("".join(sens), encoding="utf-8")
