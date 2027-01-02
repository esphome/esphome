#!/usr/bin/env python3
"""List the Wi-Fi driver libraries of a new ESP-IDF version, so that its settings table is read from flash.

The table saves more than 4 kB of RAM, but a driver that writes to it would crash. This compares the driver's settings
code with the newest version that is already listed. Only when nothing changed, on every chip, does it add the version.
In every other case, errors included, it changes nothing and the new version keeps the table in RAM.

Both versions are downloaded into a folder of their own, idf_wifi_check, which can be deleted afterwards.

Usage: script/check_esp32_wifi_libraries.py 6.1.2
"""

import argparse
from collections.abc import Callable
import difflib
from functools import partial
import hashlib
import os
from pathlib import Path
import re
import shutil
import sys

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT))

from esphome import config_validation as cv  # noqa: E402
from esphome.components.esp32 import VARIANTS, variant_has_wifi  # noqa: E402
from esphome.components.esp32_wifi.checked_libraries import CHECKED_LIBRARIES  # noqa: E402
from esphome.components.esp32_wifi.make_nvs_table import INIT, make_source, run_objdump  # noqa: E402
from esphome.espidf import framework, variant_to_idf_target  # noqa: E402
from esphome.helpers import write_file_if_changed  # noqa: E402

LIBRARIES_FILE = (
    REPO_ROOT / "esphome" / "components" / "esp32_wifi" / "checked_libraries.py"
)
OBJECT = re.compile(r"^ieee80211_nvs\.o:.*?(?=^\S+\.o:|\Z)", re.MULTILINE | re.DOTALL)
SECTION = re.compile(
    r"^(?:Disassembly of section |Contents of section |RELOCATION RECORDS FOR \[)([^\s:\]]+)\]?:\n"
    r"(.*?)(?=^(?:Disassembly of|Contents of|RELOCATION RECORDS FOR) |\Z)",
    re.MULTILINE | re.DOTALL,
)
# Notes for debuggers and tools, and the code, which is compared as instructions
NOT_DATA = (".text", ".debug", ".xt", ".comment", ".riscv.attributes")
# The place and bytes of an instruction, the place of a constant, and the address of a target whose name follows.
# A pointer in the code keeps its place, which decides who loads it.
PLACE = re.compile(
    r"^ *\w+:\t(?:[\da-f ]+\t(?=\S))?|^\t+\w+: (?=R_(?!(?:XTENSA|RISCV)_32\b))|\b[\da-f]+ (?=<)"
)
POINTER_PLACE = re.compile(r"^\w+: (?=R_)")
# What objdump makes of an address that the linker has not filled in yet
COMMENT = re.compile(r" # <.*| \(<.*")
LABEL = re.compile(r"\.L\d+")
# The sections of the function that makes the table: its code, constants and strings
INIT_SECTION = re.compile(
    rf"\.(?:text|literal|rodata)\.{INIT}(?:\.str[\d.]+)?(?: \(|$)"
)
LABEL_PLACE = re.compile(r"<(\.L\d+)>:$")
NUMBER = re.compile(r"-?\b(0x[\da-f]+|\d+)\b")
# What a name in the code stands for, except the places to jump to
SYMBOL = re.compile(r"^\w+ (?!.* \.text\S*\t.* \.L\d).*\t.* \S+$", re.MULTILINE)
INIT_STRING = f".rodata.{INIT}.str"
# A name that other files can use for the table or for a function that fills it
EXPORTED = re.compile(r"^\w+ [^l].*wifi_nvs_cfg\S*\t.* (\S+)$", re.MULTILINE)
# Written by make_source
TABLE_SIZE = re.compile(r"NVS_TABLE_SIZE = (\d+);")
# The highest number that the driver accepts: loaded into a register that is then used to refuse higher ones
LAST_SETTING = r"\t(?:li|movi(?:\.n)?)\t(\w+), ?%d\n(?:(?!.*\b\1\b).*\n)*.*\tb\w*u(?:\.\w+)?\t.*\b\1\b"
TABLE_POINTER = re.compile(r"^ *\d+ \.bss\.g_wifi_nvs_cfg +00000004 ", re.MULTILINE)


def plain(lines: list[str]) -> list[str]:
    """Return the lines without the places and the numbering of the labels in them."""
    labels = {m[1]: None for line in lines if (m := LABEL_PLACE.search(line))}
    # Numbered in the order they stand in the code, so a jump to another place is a change
    numbers = {label: f".L#{i}" for i, label in enumerate(labels)}
    return [
        LABEL.sub(
            lambda m: numbers.get(m[0], m[0]),
            COMMENT.sub("", PLACE.sub("", line)).strip(),
        )
        for line in lines
    ]


def read_sections(dump: str) -> dict[str, list[str]]:
    """Return what objdump prints for each section of the file with the settings code."""
    sections = {}
    for name, body in SECTION.findall("".join(OBJECT.findall(dump))):
        if name in sections:
            raise ValueError(f"two sections are called {name}")
        sections[name] = body.splitlines()
    return sections


def table_names(symbols: str) -> set[str]:
    """Return the names under which other files can use the table; symbols is what objdump prints for them."""
    return {"wifi_nvs_cfg", *EXPORTED.findall(symbols)}


def read_code(dump: Callable[..., str]) -> dict[str, list[str]]:
    """Return the settings code and its data by section; raise if another file uses the table.

    dump runs objdump on the library with the given options.
    """
    pointers = dump("-r")
    # objdump leaves out some names unless asked
    symbols = "".join(OBJECT.findall(dump("-t", "--special-syms")))
    others = OBJECT.sub("", pointers)
    if any(name in others for name in table_names(symbols)):
        raise ValueError("another file of the driver uses the table")
    sections = {
        name: plain(lines) for name, lines in read_sections(dump("-dr")).items()
    }
    names = sorted(SYMBOL.findall(symbols))
    # One new setting moves the strings of that function too
    sections["names"] = [name for name in names if INIT_STRING not in name]
    for title, text in (("data", dump("-s")), ("pointers", pointers)):
        for name, lines in read_sections(text).items():
            if not name.startswith(NOT_DATA):
                sections[f"{name} ({title})"] = lines
    # One new setting moves most lines of the function that makes the table. A person gets its distinct lines, without
    # numbers; the hash of all its code and data shows that something else in it changed.
    init = f".text.{INIT}"
    distinct = {NUMBER.sub("N", POINTER_PLACE.sub("", line)) for line in sections[init]}
    digest = hashlib.sha256("\n".join(n for n in names if INIT_STRING in n).encode())
    for name in [n for n in sections if INIT_SECTION.match(n)]:
        digest.update("\n".join([name, *sections.pop(name), ""]).encode())
    sections[init] = sorted(distinct)
    sections[f"all of {INIT}"] = [digest.hexdigest()]
    return sections


def compare(old: dict[str, list[str]], new: dict[str, list[str]]) -> list[str]:
    """Return the lines that differ."""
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
    # ESP-IDF names no path for a toolchain that it found on the PATH
    path = os.pathsep.join([*paths, *os.get_exec_path()])
    if tool := shutil.which(f"{prefix}-elf-objdump", path=path):
        return tool
    raise ValueError(f"{idf} has no objdump for {target}")


def library_hash(library: Path) -> str:
    return hashlib.sha256(library.read_bytes()).hexdigest()


def check_chip(old: Path, new: Path, target: str, listed: str | None) -> list[str]:
    """Return the changes that a person has to look at; raise if the library cannot be checked."""
    objdump = partial(run_objdump, find_objdump(new, target))
    old_library, new_library = (library_path(idf, target) for idf in (old, new))
    # The linker fragment names this section, and its first word is replaced
    if not TABLE_POINTER.search("".join(OBJECT.findall(objdump(new_library, "-h")))):
        raise ValueError(f"{new_library} does not have the table pointer in its place")
    # The build has to be able to read the table too
    code = "\n".join(
        read_sections(objdump(new_library, "-dr"))[".text.wifi_nvs_cfg_item_init"]
    )
    for softap in (True, False):
        source = make_source(partial(objdump, new_library), softap)
        # The driver refuses higher numbers than its last entry has
        last = int(TABLE_SIZE.search(source)[1]) - 1
        if not re.search(LAST_SETTING % last, code):
            raise ValueError(
                f"{new_library} has another number of settings than were read"
            )
    # The other libraries and the source files of the driver are not compared, so they must not know the table
    names = table_names("".join(OBJECT.findall(objdump(new_library, "-t"))))
    component = new / "components" / "esp_wifi"
    for file in (*new_library.parent.glob("*.a"), *component.rglob("*.[chsS]*")):
        content = b"" if file == new_library else file.read_bytes()
        if any(name.encode() in content for name in names):
            raise ValueError(f"{file} uses the table")
    old_code = {}  # All code of a new chip is a change
    if listed is not None:
        if library_hash(old_library) != listed:
            raise ValueError(f"{old_library} is not the library that was checked")
        old_code = read_code(partial(objdump, old_library))
    return compare(old_code, read_code(partial(objdump, new_library)))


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
    if version.extra and not version.extra.isdigit():
        raise ValueError(f"{version} is not a release, its libraries can still change")
    base = max(CHECKED_LIBRARIES, key=cv.Version.parse)
    old, new = (framework.check_esp_idf_install(v)[0] for v in (base, str(version)))
    hashes = {}
    chips = {}  # Chips by their changes, most chips have the same ones
    for variant in sorted(v for v in VARIANTS if variant_has_wifi(v)):
        target = variant_to_idf_target(variant)
        changes = check_chip(old, new, target, CHECKED_LIBRARIES[base].get(variant))
        chips.setdefault(tuple(changes), []).append(variant)
        hashes[variant] = library_hash(library_path(new, target))
    for changes, variants in chips.items():
        print(
            f"{', '.join(variants)}:",
            *(changes or ["nothing changed"]),
            sep="\n    ",
        )
    if any(chips) and not reviewed:
        print(
            f"\nNothing was written, ESP-IDF {version} keeps the table in RAM. Make sure that no changed line stores "
            "to the table or passes it to a function that does, and that the function that makes the table still only fills "
            "it, then run this again with --reviewed."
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
    # The folder that builds share can hold a custom framework source under this version. The files stay in the own
    # folder, so --reviewed lists the libraries that the person looked at.
    shared = framework.get_idf_tools_path()
    os.environ[framework.IDF_TOOLS_CACHE[0]] = str(
        shared.with_name(f"{shared.name}_wifi_check")
    )
    return 0 if check_version(args.version, args.reviewed) else 1


if __name__ == "__main__":
    sys.exit(main())
