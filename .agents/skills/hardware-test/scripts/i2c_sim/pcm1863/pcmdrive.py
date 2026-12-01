"""Drive the fake PCM1863 build over the API: pcmdrive.py HOST OUT.

Per scenario (plain, presetup, nack1, nack6) it reboots the board into the scenario, replays the transaction journal,
then sends select and mic gain changes and records the fake's PCMF lines and the entity states each change produced.
Writes OUT as plain text, one record per line, timestamps stripped so a PR and a dev run diff cleanly.
"""

import asyncio
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from aioesphomeapi import LogLevel  # noqa: E402
from apiconn import connect, log_text  # noqa: E402

HOST, OUT = sys.argv[1], sys.argv[2]
OPTIONS = ["NONE", "VIN1", "VIN2", "VIN3", "VIN4", "DIFF_1", "DIFF_2"]
GAINS = [-12.0, -0.5, 0.0, 6.0, 10.0, 23.5, 40.0, 2.0]
PCMF = re.compile(r"PCMF #\d+ t=\d+us (.*)$")
out: list[str] = []


def emit(s: str) -> None:
    print(s, flush=True)
    out.append(s)


class Dev:
    async def open(self) -> None:
        self.c = await connect(HOST, tries=60)
        ents, _ = await self.c.list_entities_services()
        self.keys = {e.name: e.key for e in ents}
        self.names = {e.key: e.name for e in ents}
        self.lines: list[str] = []
        self.states: list[str] = []
        self.c.subscribe_logs(
            lambda m: self.lines.append(log_text(m)), log_level=LogLevel.LOG_LEVEL_DEBUG
        )
        self.c.subscribe_states(self.on_state)
        await asyncio.sleep(1.5)
        self.lines.clear()
        self.states.clear()

    def on_state(self, s) -> None:
        name = self.names.get(s.key, "?")
        if name in ("Input", "Mic Gain"):
            val = getattr(s, "state", None)
            missing = getattr(s, "missing_state", False)
            self.states.append(f"{name}={'<missing>' if missing else val}")

    async def press(self, name: str, wait: float = 1.0) -> None:
        self.c.button_command(self.keys[name])
        await asyncio.sleep(wait)

    def take(self) -> tuple[list[str], list[str]]:
        lines, states = self.lines[:], self.states[:]
        self.lines.clear()
        self.states.clear()
        return lines, states


def pcmf(lines: list[str]) -> list[str]:
    return [m.group(1).strip() for ln in lines if (m := PCMF.search(ln))]


def grep(lines: list[str], word: str) -> list[str]:
    return [re.sub(r"^.*?\]: ", "", ln).strip() for ln in lines if word in ln]


async def step(d: Dev, label: str, fn, wait: float = 1.2) -> None:
    d.take()
    fn()
    await asyncio.sleep(wait)
    lines, states = d.take()
    emit(
        f"STEP {label} | writes: {', '.join(pcmf(lines)) or '-'} | states: {', '.join(states) or '-'}"
    )


async def scenario(name: str, button: str, changes: bool) -> None:
    d = Dev()
    await d.open()
    d.c.button_command(d.keys[button])
    await asyncio.sleep(1.0)
    await d.c.disconnect()
    await asyncio.sleep(6)
    d = Dev()
    await d.open()
    emit(f"=== scenario {name}")
    d.take()
    await d.press("Journal", 2.0)
    lines, _ = d.take()
    for ln in grep(lines, "JOURNAL begin"):
        emit(ln)
    for w in pcmf(lines):
        emit(f"BOOT {w}")
    await d.press("Report", 1.0)
    lines, _ = d.take()
    for ln in grep(lines, "STATE") + grep(lines, "REGS"):
        emit(f"REPORT {re.sub(r' seq=.*', '', ln)}")
    if changes:
        for opt in OPTIONS[3:] + OPTIONS[:3] + ["VIN2"]:
            await step(
                d, f"select {opt}", lambda o=opt: d.c.select_command(d.keys["Input"], o)
            )
        for g in GAINS:
            await step(
                d, f"gain {g}", lambda g=g: d.c.number_command(d.keys["Mic Gain"], g)
            )
    else:
        await step(
            d, "select VIN4", lambda: d.c.select_command(d.keys["Input"], "VIN4")
        )
        await step(d, "gain 12.5", lambda: d.c.number_command(d.keys["Mic Gain"], 12.5))
    await d.press("Report", 1.0)
    lines, _ = d.take()
    for ln in grep(lines, "STATE") + grep(lines, "REGS"):
        emit(f"END {re.sub(r' seq=', ' seq=', ln)}")
    await d.c.disconnect()


async def main() -> None:
    await scenario("plain", "Boot Plain", True)
    await scenario("presetup", "Boot Presetup", False)
    await scenario("nack1", "Boot Nack1", False)
    await scenario("nack6", "Boot Nack6", False)
    await scenario("plain-again", "Boot Plain", False)
    with Path(OUT).open("w", encoding="utf-8") as f:
        f.write("\n".join(out) + "\n")


asyncio.run(main())
