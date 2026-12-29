#!/usr/bin/env python3
"""List the Wi-Fi driver libraries of a new ESP-IDF version, so that its settings table is read from flash.

The table saves more than 4 kB of RAM, but a driver that writes to it would crash. This compares the driver's settings
code with the newest version that is already listed. Only when nothing but numbers changed, on every chip, does it add
the version. In every other case, errors included, it changes nothing and the new version keeps the table in RAM.

Usage: script/check_esp32_wifi_libraries.py 6.1.2
"""

from __future__ import annotations

import argparse
import difflib
from functools import partial
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT))

from esphome import config_validation as cv  # noqa: E402
from esphome.components.esp32 import VARIANTS, variant_has_wifi  # noqa: E402
from esphome.components.esp32_wifi.checked_libraries import CHECKED_LIBRARIES  # noqa: E402
from esphome.components.esp32_wifi.make_nvs_table import INIT, make_source  # noqa: E402
from esphome.espidf import framework, variant_to_idf_target  # noqa: E402
from esphome.helpers import write_file_if_changed  # noqa: E402

LIBRARIES_FILE = (
    REPO_ROOT / "esphome" / "components" / "esp32_wifi" / "checked_libraries.py"
)
OBJECT = re.compile(r"^ieee80211_nvs\.o:.*?(?=^\S+\.o:|\Z)", re.MULTILINE | re.DOTALL)
SECTION = re.compile(
    r"^Disassembly of section (\S+):\n(.*?)(?=^Disassembly of section|\Z)",
    re.MULTILINE | re.DOTALL,
)
# The place and bytes of an instruction, and the jump target and constant that are also in a relocation
NOISE = re.compile(r"^ *\w+:\t[\da-f ]+\t|^\t+\w+: (?=R_)|\b[\da-f]+ <.*|\(\w+ <.*")
NUMBER = re.compile(r"-?\b(0x[\da-f]+|\d+)\b")


def plain(line: str) -> str:
    """Return the line without what may differ; a line of an unknown kind is compared too."""
    line = NOISE.sub("", line).strip()
    if line.startswith("R_"):
        # Local labels are renumbered, but .LANCHORn is a variable and stays
        return re.sub(r"\.LC?\d+", ".L", line)
    return NUMBER.sub("N", line)


def read_code(dump: str) -> dict[str, list[str]]:
    """Return the settings code by section; raise if it is not there."""
    sections = {}
    for name, body in SECTION.findall("".join(OBJECT.findall(dump))):
        sections.setdefault(name, []).extend(map(plain, body.splitlines()))
    # It makes the table with the same few lines for each setting, so a new setting is no change
    init = f".text.{INIT}"
    sections[init] = sorted({NUMBER.sub("N", line) for line in sections[init]})
    return sections


def compare(old: dict[str, list[str]], new: dict[str, list[str]]) -> list[str]:
    """Return the lines that differ in more than a number of an instruction."""
    changes = []
    for name in sorted(old.keys() | new.keys()):
        changes += difflib.unified_diff(
            old.get(name, []), new.get(name, []), name, name, lineterm="", n=2
        )
    return changes


def library_path(idf: Path, target: str) -> Path:
    return idf / "components" / "esp_wifi" / "lib" / target / "libnet80211.a"


def find_objdump(idf: Path, target: str) -> str:
    """Return the objdump that a build with this ESP-IDF uses."""
    # pylint: disable-next=protected-access
    paths, _ = framework._get_idf_tool_paths(
        idf, os.environ | {"IDF_TOOLS_PATH": str(framework.get_idf_tools_path())}
    )
    prefix = f"xtensa-{target}" if target in framework.XTENSA_TARGETS else "riscv32-esp"
    if tool := shutil.which(f"{prefix}-elf-objdump", path=os.pathsep.join(paths)):
        return tool
    raise ValueError(f"{idf} has no objdump for {target}")


def run_objdump(tool: str, library: Path, *args: str) -> str:
    return subprocess.run(
        [tool, *args, str(library)], check=True, stdout=subprocess.PIPE, text=True
    ).stdout


def library_hash(library: Path) -> str:
    return hashlib.sha256(library.read_bytes()).hexdigest()


def check_chip(old: Path, new: Path, target: str, listed: str | None) -> list[str]:
    """Return the changes that a person has to look at; raise if the library cannot be checked."""
    objdump = partial(run_objdump, find_objdump(new, target))
    old_library, new_library = (library_path(idf, target) for idf in (old, new))
    # The build has to be able to read the table too
    for softap in (True, False):
        make_source(partial(objdump, new_library), softap)
    old_code = {}  # All code of a new chip is a change
    if listed is not None:
        if library_hash(old_library) != listed:
            raise ValueError(f"{old_library} is not the library that was checked")
        old_code = read_code(objdump(old_library, "-dr"))
    return compare(old_code, read_code(objdump(new_library, "-dr")))


def render(libraries: dict[str, dict[str, str]]) -> str:
    """Return checked_libraries.py with another list."""
    start = "CHECKED_LIBRARIES = {\n"
    head, _ = LIBRARIES_FILE.read_text(encoding="utf-8").split(start)
    lines = []
    for version, hashes in libraries.items():
        lines.append(f'    "{version}": {{')
        lines += [f'        "{chip}": "{value}",' for chip, value in hashes.items()]
        lines.append("    },")
    return head + start + "\n".join([*lines, "}", ""])


def check_version(version: cv.Version, reviewed: bool) -> bool:
    """Add the version to the list if that is safe on every chip; any error leaves the list as it is."""
    base = max(CHECKED_LIBRARIES, key=cv.Version.parse)
    old, new = (framework.check_esp_idf_install(v)[0] for v in (base, str(version)))
    hashes = {}
    changed = False
    for variant in sorted(v for v in VARIANTS if variant_has_wifi(v)):
        target = variant_to_idf_target(variant)
        changes = check_chip(old, new, target, CHECKED_LIBRARIES[base].get(variant))
        print(f"{variant}:", *(changes or ["only numbers changed"]), sep="\n    ")
        changed |= bool(changes)
        hashes[variant] = library_hash(library_path(new, target))
    if changed and not reviewed:
        print(
            f"\nNothing was written, ESP-IDF {version} keeps the table in RAM. Make sure that no changed line stores to "
            "the table or passes it to a function that does, then run this again with --reviewed."
        )
        return False
    write_file_if_changed(
        LIBRARIES_FILE, render({**CHECKED_LIBRARIES, str(version): hashes})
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
