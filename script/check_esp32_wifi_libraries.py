#!/usr/bin/env python3
"""List the Wi-Fi driver libraries of a new ESP-IDF version, so that its settings table is read from flash.

The table saves more than 4 kB of RAM, but a driver that writes to it would crash. This compares the driver's settings
code with the newest version that is already listed. Only when nothing but numbers changed, on every chip, does it add
the version. In every other case, errors included, it changes nothing and the new version keeps the table in RAM.

Usage: script/check_esp32_wifi_libraries.py 6.1.2
"""

from __future__ import annotations

import argparse
from collections.abc import Callable
import difflib
import hashlib
from pathlib import Path
import re
import subprocess
import sys

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT))

from esphome import config_validation as cv  # noqa: E402
from esphome.components.esp32 import VARIANTS, variant_has_wifi  # noqa: E402
from esphome.components.esp32_wifi.checked_libraries import CHECKED_LIBRARIES  # noqa: E402
from esphome.components.esp32_wifi.make_nvs_table import INIT, make_source  # noqa: E402
from esphome.espidf.framework import check_esp_idf_install, get_idf_tools_path  # noqa: E402
from esphome.helpers import write_file_if_changed  # noqa: E402

LIBRARIES_FILE = (
    REPO_ROOT / "esphome" / "components" / "esp32_wifi" / "checked_libraries.py"
)
# Without these the object was not read as expected
REQUIRED = {
    f".text.{name}"
    for name in (
        INIT,
        "wifi_nvs_init",
        "wifi_nvs_deinit",
        "wifi_nvs_load",
        "wifi_nvs_set",
    )
}
OBJECT = re.compile(r"^ieee80211_nvs\.o:.*?(?=^\S+\.o:|\Z)", re.MULTILINE | re.DOTALL)
SECTION = re.compile(
    r"^Disassembly of section (\S+):\n(.*?)(?=^Disassembly of section|\Z)",
    re.MULTILINE | re.DOTALL,
)
INSTRUCTION = re.compile(r" *\w+:\t[\da-f ]+\t(.*)")
RELOCATION = re.compile(r"\t+\w+: (R_\w+)\t(.*)")
NUMBER = re.compile(r"-?\b(0x[\da-f]+|\d+)\b")


def read_code(dump: str) -> dict[str, list[str]]:
    """Return the settings code by section, without what differs between two builds of the same source."""
    if (code := OBJECT.search(dump)) is None:
        raise ValueError("the library has no ieee80211_nvs.o")
    sections = {}
    for name, body in SECTION.findall(code[0]):
        lines = sections.setdefault(name, [])
        for line in body.splitlines():
            if m := INSTRUCTION.fullmatch(line):
                # objdump adds the target of a jump and the value of a constant, both also in a relocation
                text = re.sub(r"\b[\da-f]+ <.*|\(\w+ <.*", "", m[1])
                lines.append(text.replace("\t", " ").strip())
            elif m := RELOCATION.fullmatch(line):
                lines.append(re.sub(r"\.L\w*", ".L", f"{m[1]} {m[2]}"))
            elif line.strip() and not re.fullmatch(r"\w+ <.*>:|\t*\.\.\.", line):
                raise ValueError(f"cannot read the objdump line {line!r}")
    if missing := REQUIRED - {name for name, lines in sections.items() if lines}:
        raise ValueError(f"the library has no {', '.join(sorted(missing))}")
    # It makes the table, before it can be in flash, and changes with every new setting
    del sections[f".text.{INIT}"]
    return sections


def compare(old: dict[str, list[str]], new: dict[str, list[str]]) -> list[str]:
    """Return the lines that differ in more than a number of an instruction."""

    def plain(line: str) -> str:
        return line if line.startswith("R_") else NUMBER.sub("N", line)

    changes = []
    for name in sorted(old.keys() | new.keys()):
        before, after = ([plain(x) for x in code.get(name, [])] for code in (old, new))
        diff = list(difflib.unified_diff(before, after, lineterm="", n=2))[2:]
        if diff or (name in old) != (name in new):
            changes += [f"{name}:", *diff]
    return changes


def objdump_for(framework: Path, chip: str) -> Callable[..., str]:
    """Return a function that runs the objdump of the chip on its Wi-Fi library."""
    # The newest one for both libraries, so that they are printed the same way
    tools = get_idf_tools_path() / "tools"
    found = sorted(
        tools.glob(f"xtensa-*/*/*/bin/xtensa-{chip}-elf-objdump*")
    ) or sorted(tools.glob("riscv32-*/*/*/bin/riscv32-esp-elf-objdump*"))
    if not found:
        raise ValueError("no objdump found")

    def dump(*args: str) -> str:
        return subprocess.run(
            [str(found[-1]), *args, str(library_path(framework, chip))],
            check=True,
            stdout=subprocess.PIPE,
            text=True,
        ).stdout

    return dump


def library_path(framework: Path, chip: str) -> Path:
    return framework / "components" / "esp_wifi" / "lib" / chip / "libnet80211.a"


def library_hash(framework: Path, chip: str) -> str:
    return hashlib.sha256(library_path(framework, chip).read_bytes()).hexdigest()


def check_chip(chip: str, old: Path, new: Path, listed: str | None) -> list[str]:
    """Return the changes that a person has to look at; raise if the library cannot be checked."""
    new_dump = objdump_for(new, chip)
    # The build has to be able to read the table too
    for softap in (True, False):
        make_source(new_dump, softap)
    new_code = read_code(new_dump("-dr"))
    if listed is None:
        return ["new chip, look at all of its code:", *compare({}, new_code)]
    if library_hash(old, chip) != listed:
        raise ValueError(
            f"{library_path(old, chip)} is not the library that was checked"
        )
    return compare(read_code(objdump_for(old, chip)("-dr")), new_code)


def render(libraries: dict[cv.Version, dict[str, str]]) -> str:
    """Return the source of checked_libraries.py."""
    lines = [
        '"""SHA-256 of libnet80211.a for each ESP-IDF version and chip whose settings table may be in flash.',
        "",
        "Made by script/check_esp32_wifi_libraries.py. The driver must never write to the table, and nothing checks that",
        "later, so do not add a version by hand.",
        '"""',
        "",
        "import esphome.config_validation as cv",
        "",
        "CHECKED_LIBRARIES = {",
    ]
    for version, hashes in sorted(libraries.items(), reverse=True):
        parts = [str(version.major), str(version.minor), str(version.patch)]
        if version.extra:
            parts.append(f'"{version.extra}"')
        lines.append(f"    cv.Version({', '.join(parts)}): {{")
        lines += [f'        "{chip}": "{value}",' for chip, value in hashes.items()]
        lines.append("    },")
    return "\n".join([*lines, "}", ""])


def check_version(version: cv.Version, reviewed: bool) -> bool:
    """Add the version to the list if that is safe on every chip; any error leaves the list as it is."""
    variants = sorted(v for v in VARIANTS if variant_has_wifi(v))
    if set(variants) <= CHECKED_LIBRARIES.get(version, {}).keys():
        print(f"ESP-IDF {version} is already listed.")
        return True
    base = max(CHECKED_LIBRARIES)
    old, new = (check_esp_idf_install(str(v))[0] for v in (base, version))
    hashes = {}
    changed = False
    for variant in variants:
        print(f"{variant}: ", end="", flush=True)
        chip = variant.lower()
        if changes := check_chip(chip, old, new, CHECKED_LIBRARIES[base].get(variant)):
            changed = True
            print("CHANGED", *changes, sep="\n    ")
        else:
            print("only numbers changed")
        hashes[variant] = library_hash(new, chip)
    if changed and not reviewed:
        print(
            f"\nNothing was written, ESP-IDF {version} keeps the table in RAM. Make sure that no changed line stores to "
            "the table or passes it to a function that does, then run this again with --reviewed."
        )
        return False
    write_file_if_changed(
        LIBRARIES_FILE, render({**CHECKED_LIBRARIES, version: hashes})
    )
    print(
        f"\nAdded ESP-IDF {version}. Before merging, test Wi-Fi on a RISC-V and an Xtensa board: connect, change saved "
        "settings, and turn Wi-Fi off and on."
    )
    return True


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("version", type=cv.Version.parse, help="new ESP-IDF version")
    parser.add_argument(
        "--reviewed",
        action="store_true",
        help="add the version although code changed: a person looked at every changed line",
    )
    args = parser.parse_args()
    return 0 if check_version(args.version, args.reviewed) else 1


if __name__ == "__main__":
    sys.exit(main())
