"""Word-only IRAM features (``cg.word_only_feature``): on only when the linked firmware leaves room for them.

The writer generates ``esphome/core/word_only_features.h`` from the last decisions (a new feature starts on).
After the link the native ESP-IDF build reads the IRAM left after the code from the ELF; the gated code runs
from flash, so turning it on does not move that number. When a decision changes, the header is rewritten and
the build runs again.
"""

from __future__ import annotations

from dataclasses import dataclass, field
import logging
from pathlib import Path

from esphome.core import CORE, EsphomeError, core_data_accessor
from esphome.helpers import write_file, write_file_if_changed

_LOGGER = logging.getLogger(__name__)

HEADER_TARGET = "esphome/core/word_only_features.h"
# The IRAM heap's own TLSF control data and alignment
SPARE_MARGIN = 2048
# TLSF block header in front of each allocation and its smallest payload
HEAP_BLOCK_OVERHEAD = 4
HEAP_MIN_PAYLOAD = 12
# Bytes these options add to each request: the poisoning canaries and the owner task
_HEAP_OPTION_BYTES = {
    "CONFIG_HEAP_POISONING_LIGHT": 12,
    "CONFIG_HEAP_POISONING_COMPREHENSIVE": 12,
    "CONFIG_HEAP_TASK_TRACKING": 4,
}
# Linker symbols: end of the IRAM code and the start of SRAM1 (the end of the word-only region)
_IRAM_END = "_iram_end"
_SRAM0_END = "_sram1_iram_start"
_OFF_MARK = ": off"


# Blocks requested: (count, bytes each). Their heap cost is worked out at the decision, once the sdkconfig is final.
Blocks = list[tuple[int, int]]


@dataclass
class WordOnlyFeaturesData:
    # define -> its blocks, in request order
    features: dict[str, Blocks] = field(default_factory=dict)
    # Blocks that are always allocated (cg.word_only_reserve, cg.word_only_buffer)
    reserved: Blocks = field(default_factory=list)
    # Defines a request left out (psram=True with PSRAM on): off whatever the other requests for them say
    excluded: set[str] = field(default_factory=set)
    # What the post-link check wrote: define -> on
    decided: dict[str, bool] = field(default_factory=dict)


_get_data = core_data_accessor("word_only_features", WordOnlyFeaturesData)


def heap_option_bytes() -> int:
    """Bytes the heap debug options add to each request.

    Read from the resolved sdkconfig of the build when there is one (menuconfig may differ from the YAML), else
    from the requested options. An unreadable sdkconfig raises OSError or UnicodeDecodeError, which the post-link
    check turns into all off.
    """
    import re

    from esphome.components.esp32 import is_idf_sdkconfig_option_enabled
    from esphome.components.esp32.const import KEY_ESP32, KEY_SDKCONFIG_OPTIONS

    if CORE.build_path is not None:
        sdkconfig_h = CORE.relative_build_path("build", "config", "sdkconfig.h")
        try:
            resolved = sdkconfig_h.read_text(encoding="utf-8")
        except FileNotFoundError:
            # Always written by the link; the YAML options can differ from menuconfig
            _LOGGER.warning(
                "Word-only IRAM: %s not found, heap options taken from the YAML",
                sdkconfig_h,
            )
            resolved = None
        if resolved is not None:
            return sum(
                nbytes
                for name, nbytes in _HEAP_OPTION_BYTES.items()
                if re.search(rf"^#define\s+{name}\s+1\b", resolved, re.MULTILINE)
            )
    if KEY_SDKCONFIG_OPTIONS not in CORE.data.get(KEY_ESP32, {}):
        return 0
    return sum(
        nbytes
        for name, nbytes in _HEAP_OPTION_BYTES.items()
        if is_idf_sdkconfig_option_enabled(name)
    )


def heap_bytes(count: int, size: int, option_bytes: int) -> int:
    """Heap the word-only allocator uses for ``count`` blocks of ``size`` bytes, with ``heap_option_bytes()``.

    The heap debug options add to the request first; TLSF then rounds that to a word, raises it to its
    smallest payload, and splits a free block down to it, so only its block header adds to the result. An empty
    block is no allocation (``word_only_calloc(0)`` returns nullptr), so it costs nothing.
    """
    if size == 0:
        return 0
    request = size + option_bytes
    return count * (max((request + 3) // 4 * 4, HEAP_MIN_PAYLOAD) + HEAP_BLOCK_OVERHEAD)


def _cost(blocks: Blocks, option_bytes: int) -> int:
    return sum(heap_bytes(count, nbytes, option_bytes) for count, nbytes in blocks)


def add_feature(define: str, nbytes: int, count: int = 1) -> None:
    _get_data().features.setdefault(define, []).append((count, nbytes))


def exclude(define: str) -> None:
    """Keep ``define`` off: one of its requests does not use the word-only heap."""
    _get_data().excluded.add(define)


def add_reserved(nbytes: int, count: int = 1) -> None:
    _get_data().reserved.append((count, nbytes))


def costs() -> tuple[dict[str, int], int]:
    """Heap bytes each feature needs, in request order, and the reserved bytes. Reads the sdkconfig once."""
    data = _get_data()
    option_bytes = heap_option_bytes()
    return {
        define: _cost(blocks, option_bytes) for define, blocks in data.features.items()
    }, _cost(data.reserved, option_bytes)


def _header_path() -> Path:
    return CORE.relative_src_path(*HEADER_TARGET.split("/"))


def _decisions_in(text: str) -> dict[str, bool]:
    """Decisions in a header the last build left: define -> on."""
    decisions: dict[str, bool] = {}
    for line in text.splitlines():
        # A truncated "#define " line names nothing
        if line.startswith("#define ") and len(words := line.split()) > 1:
            decisions[words[1]] = True
        elif line.startswith("// ") and line.endswith(_OFF_MARK):
            decisions[line[3 : -len(_OFF_MARK)]] = False
    return decisions


def _render(decisions: dict[str, bool]) -> str:
    lines = [
        "#pragma once",
        "// Generated: word-only IRAM features that fit the IRAM left after the code",
    ]
    lines += [
        f"#define {define}" if on else f"// {define}{_OFF_MARK}"
        for define, on in decisions.items()
    ]
    return "\n".join(lines) + "\n"


def write_header(path: Path) -> bool:
    """Write the header before the build from the one ``path`` holds: the last decisions, a new feature on;
    all on in testing mode. True when it changed."""
    try:
        previous = path.read_text(encoding="utf-8")
    except FileNotFoundError:
        previous = ""
    except (OSError, UnicodeDecodeError) as err:
        # Every feature starts on again; the link decides anew. Replaced, not compared: comparing would read it
        # again, and an unreadable file may not be writable in place either.
        _LOGGER.warning("Could not read %s: %s", path, err)
        write_file(path, _render(_initial_decisions({})))
        return True
    return write_file_if_changed(
        path, _render(_initial_decisions(_decisions_in(previous)))
    )


def _initial_decisions(last: dict[str, bool]) -> dict[str, bool]:
    """The last decisions, a new feature on; all on in testing mode."""
    data = _get_data()
    return {
        define: define not in data.excluded
        and (CORE.testing_mode or last.get(define, True))
        for define in data.features
    }


def requested() -> bool:
    """Whether any component asked for a word-only feature."""
    return bool(_get_data().features)


def spare_iram(elf: Path) -> int:
    """Bytes of SRAM0 IRAM after the code: the 32-bit-only heap. 0 when the code reaches SRAM1.

    Raises ``ValueError`` or ``OSError`` when the ELF cannot be read, and ``EsphomeError`` when a readable ELF lacks
    the linker symbols or defines one twice: the linker script changed, which must not silently turn every feature
    off.
    """
    from esphome.espidf.elf32 import symbol_values

    symbols = symbol_values(elf, (_IRAM_END, _SRAM0_END))
    if _IRAM_END not in symbols or _SRAM0_END not in symbols:
        raise EsphomeError(
            f"{elf} has no {_IRAM_END} / {_SRAM0_END} symbols; the ESP-IDF linker script no longer exports "
            "what the word-only IRAM features measure"
        )
    return max(0, symbols[_SRAM0_END] - (symbols[_IRAM_END] + 3) // 4 * 4)


def decide(spare: int) -> tuple[dict[str, bool], str]:
    """Features in request order while they fit, after the reserved memory and the margin."""
    features, reserved = costs()
    budget = spare - reserved - SPARE_MARGIN
    decisions: dict[str, bool] = {}
    parts: list[str] = []
    excluded = _get_data().excluded
    for define, need in features.items():
        decisions[define] = define not in excluded and need <= budget
        if define in excluded:
            parts.append(f"{define} off (a request opted out with PSRAM)")
        elif decisions[define]:
            budget -= need
            parts.append(f"{define} on ({need} B)")
        else:
            parts.append(f"{define} off (needs {need} B, {max(budget, 0)} B left)")
    summary = (
        f"Word-only IRAM: {spare} B free after code, {reserved} B reserved, "
        f"{SPARE_MARGIN} B margin; " + ", ".join(parts)
    )
    return decisions, summary


def _decide_from(elf: Path) -> tuple[dict[str, bool], str] | str:
    """Decisions and their summary from the linked firmware, or why it could not be read."""
    # A file it cannot read never fails the build
    try:
        spare = spare_iram(elf)
    except (OSError, ValueError) as err:
        return f"could not read the free IRAM from {elf}: {err}"
    try:
        return decide(spare)
    except (OSError, UnicodeDecodeError) as err:
        return f"could not read the resolved sdkconfig: {err}"


def check_after_link(elf: Path) -> bool:
    """Decide from the linked firmware; True when the header changed and the build must run again."""
    features = _get_data().features
    if not features or CORE.testing_mode:
        return False
    result = _decide_from(elf)
    if isinstance(result, str):
        _LOGGER.warning("Word-only IRAM: all off, %s", result)
        decisions = dict.fromkeys(features, False)
    else:
        decisions, summary = result
        _LOGGER.info("%s", summary)
    _get_data().decided = decisions
    return write_file_if_changed(_header_path(), _render(decisions))


def check_after_rebuild(elf: Path) -> None:
    """After the rebuild a changed header caused: warn when a feature it turned on no longer fits.

    Gated code must not change the linked IRAM use, so this only catches a feature that breaks that rule. It warns
    rather than fails: the firmware still runs (the allocations fall back to DRAM), and the next build turns the
    feature off.
    """
    enabled = [define for define, on in _get_data().decided.items() if on]
    if not enabled:
        return
    result = _decide_from(elf)
    if isinstance(result, str):
        _LOGGER.warning(
            "Word-only IRAM: could not check the rebuilt firmware, %s", result
        )
        return
    fits, summary = result
    if overfull := [define for define in enabled if not fits[define]]:
        _LOGGER.warning(
            "Word-only IRAM: the rebuild changed the IRAM in use; no longer fitting, so the next build turns "
            "them off: %s. %s",
            ", ".join(overfull),
            summary,
        )
