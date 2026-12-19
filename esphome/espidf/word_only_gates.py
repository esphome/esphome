"""Decide after the link which requested word-only IRAM features fit (``cg.request_word_only_iram``).

The spare IRAM is read from the ELF (gated code runs from flash, so turning it on does not move it). The
decisions live in ``src/word_only_features.h``, which ``esphome/core/word_only_gates.h`` includes; when they
change, the build runs again.
"""

from __future__ import annotations

from dataclasses import dataclass, field
import logging
from pathlib import Path
import struct

from esphome.core import CORE, core_data_accessor

_LOGGER = logging.getLogger(__name__)

HEADER_NAME = "word_only_features.h"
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
    # define -> heap bytes it needs, in request order
    requests: dict[str, int] = field(default_factory=dict)
    # Heap bytes of word-only buffers that are always allocated (cg.word_only_buffer)
    reserved: int = 0


_get_data = core_data_accessor("word_only_gates", WordOnlyGatesData)


def heap_bytes(count: int, size: int) -> int:
    """Heap the word-only allocator uses for ``count`` blocks of ``size`` bytes."""
    return count * ((size + 3) // 4 * 4 + HEAP_BLOCK_OVERHEAD)


def add_request(define: str, nbytes: int) -> None:
    data = _get_data()
    data.requests[define] = data.requests.get(define, 0) + nbytes


def add_reserved(nbytes: int) -> None:
    _get_data().reserved += nbytes


def _header_path() -> Path:
    return CORE.relative_src_path(HEADER_NAME)


def _read_header() -> dict[str, bool]:
    """Decisions from the last build: define -> on."""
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
    """Write the header before the build from the last decisions; a new request starts on."""
    requests = _get_data().requests
    if not requests:
        _header_path().unlink(missing_ok=True)
        return
    last = _read_header()
    # Testing mode links with an oversized IRAM, so the gated code is always compiled
    _write_header(
        {define: CORE.testing_mode or last.get(define, True) for define in requests}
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
    for section in sections:
        sh_type, offset, size, link, entsize = (
            section[1],
            section[4],
            section[5],
            section[6],
            section[9],
        )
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


def decide(spare: int) -> tuple[dict[str, bool], str]:
    """Each request in request order while the rest fits; the reserved buffers and the margin come first."""
    data = _get_data()
    budget = spare - data.reserved - SPARE_MARGIN
    decisions: dict[str, bool] = {}
    parts: list[str] = []
    for define, need in data.requests.items():
        decisions[define] = need <= budget
        if decisions[define]:
            budget -= need
            parts.append(f"{define} on ({need} B)")
        else:
            parts.append(f"{define} off (needs {need} B, {max(budget, 0)} B left)")
    summary = (
        f"Word-only IRAM: {spare} B free after code, {data.reserved} B in buffers, "
        f"{SPARE_MARGIN} B margin; " + ", ".join(parts)
    )
    return decisions, summary


def check_after_link(elf: Path) -> bool:
    """Decide from the linked firmware; True when a decision changed and the build must run again."""
    if not _get_data().requests or CORE.testing_mode:
        return False
    decisions, summary = decide(spare_iram(elf))
    _LOGGER.info("%s", summary)
    if decisions == _read_header():
        return False
    _write_header(decisions)
    return True
