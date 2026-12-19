"""Compile word-only IRAM features in only when the linked firmware leaves room for their data.

The spare IRAM is read from the ELF after the link (the gated code runs from flash, so it does not move it).
The decision lives in ``src/word_only_gates.h``; when it changes, the build runs again.
"""

from __future__ import annotations

from dataclasses import dataclass, field
import logging
from pathlib import Path
import struct

from esphome.core import CORE, core_data_accessor

_LOGGER = logging.getLogger(__name__)

HEADER_NAME = "word_only_gates.h"
# The IRAM heap's own TLSF control data and alignment
SPARE_MARGIN = 2048
# TLSF block header in front of each allocation (heap poisoning off)
HEAP_BLOCK_OVERHEAD = 4
# Linker symbols: end of the IRAM code and the start of SRAM1 (the end of the word-only region)
_IRAM_END = "_iram_end"
_SRAM0_END = "_sram1_iram_start"
_OFF_MARK = ": off"


@dataclass
class WordOnlyGatesData:
    # define -> bytes it needs from the word-only heap, in registration order
    gates: dict[str, int] = field(default_factory=dict)
    # Bytes other word-only buffers take from the same heap
    other_bytes: int = 0


_get_data = core_data_accessor("word_only_gates", WordOnlyGatesData)


def heap_bytes(count: int, size: int) -> int:
    """Heap the word-only allocator uses for ``count`` blocks of ``size`` bytes."""
    return count * ((size + 3) // 4 * 4 + HEAP_BLOCK_OVERHEAD)


def register_gate(define: str, count: int, size: int) -> None:
    """Define ``define`` in ``word_only_gates.h`` only when ``count`` allocations of ``size`` bytes fit."""
    _get_data().gates[define] = heap_bytes(count, size)


def add_word_only_demand(count: int, size: int) -> None:
    """Account for word-only allocations that are always made, ahead of every gate."""
    _get_data().other_bytes += heap_bytes(count, size)


def _header_path() -> Path:
    return CORE.relative_src_path(HEADER_NAME)


def _read_header() -> dict[str, bool]:
    """Gate decisions from the last build: define -> enabled."""
    try:
        text = _header_path().read_text(encoding="utf-8")
    except OSError:
        return {}
    decisions: dict[str, bool] = {}
    for line in text.splitlines():
        if line.startswith("#define "):
            decisions[line.split()[1]] = True
        elif line.startswith("// ") and line.endswith(_OFF_MARK):
            decisions[line[3 : -len(_OFF_MARK)]] = False
    return decisions


def _write_header(decisions: dict[str, bool]) -> None:
    lines = [
        "#pragma once",
        "// Generated: word-only IRAM features that fit the IRAM left after the code",
    ]
    for define, enabled in decisions.items():
        lines.append(f"#define {define}" if enabled else f"// {define}{_OFF_MARK}")
    content = "\n".join(lines) + "\n"
    path = _header_path()
    try:
        if path.read_text(encoding="utf-8") == content:
            return
    except OSError:
        pass
    path.write_text(content, encoding="utf-8")


def prepare() -> None:
    """Write the header before the build from the last decisions; gates seen for the first time start on."""
    gates = _get_data().gates
    if not gates:
        _header_path().unlink(missing_ok=True)
        return
    last = _read_header()
    # Testing mode links with an oversized IRAM, so the gated code is always compiled
    _write_header(
        {define: CORE.testing_mode or last.get(define, True) for define in gates}
    )


def _elf_symbols(elf: Path, names: set[str]) -> dict[str, int]:
    """Values of the named symbols in a 32-bit little-endian ELF."""
    data = elf.read_bytes()
    shoff = struct.unpack_from("<I", data, 0x20)[0]
    shentsize, shnum = struct.unpack_from("<HH", data, 0x2E)
    sections = [
        struct.unpack_from("<10I", data, shoff + i * shentsize) for i in range(shnum)
    ]
    found: dict[str, int] = {}
    for (
        _name,
        sh_type,
        _flags,
        _addr,
        offset,
        size,
        link,
        _info,
        _align,
        entsize,
    ) in sections:
        if sh_type != 2 or entsize == 0:  # SHT_SYMTAB
            continue
        str_off = sections[link][4]
        for pos in range(offset, offset + size, entsize):
            st_name, st_value = struct.unpack_from("<II", data, pos)
            end = data.index(b"\0", str_off + st_name)
            name = data[str_off + st_name : end].decode("ascii", "replace")
            if name in names:
                found[name] = st_value
    return found


def spare_iram(elf: Path) -> int:
    """Bytes of SRAM0 IRAM after the code: the 32-bit-only heap. 0 when the code reaches SRAM1."""
    symbols = _elf_symbols(elf, {_IRAM_END, _SRAM0_END})
    if _IRAM_END not in symbols or _SRAM0_END not in symbols:
        return 0
    return max(0, symbols[_SRAM0_END] - (symbols[_IRAM_END] + 3) // 4 * 4)


def check_after_link(elf: Path) -> bool:
    """Decide each gate from the linked firmware; True when the header changed and the build must run again."""
    data = _get_data()
    if not data.gates or CORE.testing_mode:
        return False
    spare = spare_iram(elf)
    budget = spare - data.other_bytes - SPARE_MARGIN
    decisions: dict[str, bool] = {}
    for define, need in data.gates.items():
        decisions[define] = need <= budget
        if decisions[define]:
            budget -= need
        _LOGGER.info(
            "Word-only IRAM: %d B left after the code, %d B already taken; %s needs %d B: %s",
            spare,
            data.other_bytes,
            define,
            need,
            "on" if decisions[define] else "off",
        )
    if decisions == _read_header():
        return False
    _write_header(decisions)
    return True
