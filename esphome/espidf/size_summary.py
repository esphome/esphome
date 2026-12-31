"""PlatformIO-format RAM/Flash one-liners after a native ESP-IDF build.

The ninja ``size`` target (built together with ``all`` in
``toolchain.run_compile``) prints the per-region table inline as part
of the build. This module adds two summary lines underneath,
byte-identical to PlatformIO's output:

    RAM:   [====      ]  26.5% (used 47932 bytes from 180736 bytes)
    Flash: [===       ]  48.4% (used 888511 bytes from 1835008 bytes)

The format matches ``script/ci_memory_impact_extract.py`` so CI memory
analysis works unchanged on native ESP-IDF builds. RAM usage comes from
the DRAM region of the linker map (named DIRAM on unified chips and HP
SRAM on the ESP32-C5). Flash used is the
exact image size matching the ``Total image size`` line: json2
``total_size`` when present, otherwise derived from the ELF (see
``_image_size_from_elf``). Flash total is taken from
``partitions.csv`` using PlatformIO's rule (first app partition whose
subtype is ``factory`` or ``ota_0``; see
``platform-espressif32/builder/main.py::_update_max_upload_size``).

Structured size data is produced at link time by a CMake POST_BUILD
custom command (see ``build_gen/espidf.py``) which writes
``esp_idf_size.json`` (``--format=json2``, a per-memory-type summary)
next to the ELF; we read that rather than re-running ``esp_idf_size``.
"""

from __future__ import annotations

import csv
import json
import logging
from pathlib import Path

from esphome.build_helpers.size_summary import print_size_line
from esphome.espidf.elf32 import SHF_ALLOC, SHT_PROGBITS, section_headers

_LOGGER = logging.getLogger(__name__)
_SIZE_SUFFIXES = {"K": 1024, "M": 1024 * 1024}


def _parse_size(token: str) -> int:
    token = token.strip()
    if not token:
        return 0
    if token.startswith(("0x", "0X")):
        return int(token, 16)
    suffix = token[-1].upper()
    if suffix in _SIZE_SUFFIXES:
        return int(token[:-1]) * _SIZE_SUFFIXES[suffix]
    return int(token)


def _find_app_partition_size(partitions_csv: Path) -> int:
    """Return the size of the firmware's app partition.

    Mirrors PlatformIO's ``platform-espressif32/builder/main.py::
    _update_max_upload_size``: take the first ``app``-type partition
    whose subtype is ``factory`` or ``ota_0``. Order matters because
    layouts like Adafruit's ``partitions-4MB-tinyuf2.csv`` repurpose
    ``factory`` for a UF2 bootloader before the real OTA slot, so a
    naive "prefer factory" rule would pick the wrong row. Raises
    ``ValueError`` if no qualifying partition is present.
    """
    if not partitions_csv.is_file():
        raise ValueError(f"partitions.csv not found at {partitions_csv}")
    for row in csv.reader(partitions_csv.read_text(encoding="utf-8").splitlines()):
        cells = [c.strip() for c in row]
        if not cells or cells[0].startswith("#") or len(cells) < 5:
            continue
        ptype, psubtype, psize = cells[1], cells[2], cells[4]
        if ptype in ("app", "0") and psubtype in ("factory", "ota_0"):
            return _parse_size(psize)
    raise ValueError(f"No app+factory or app+ota_0 partition in {partitions_csv}")


def _image_size_from_elf(elf: Path) -> int:
    """Sum the allocated PROGBITS section sizes from an ELF32 file.

    Matches ``esp_idf_size.ng.memorymap._get_image_size`` byte for byte;
    esptool's ``ELFFile`` filters sections differently and would not.
    Raises ``ValueError`` for anything but a well-formed ELF32 LE file.
    """
    total = sum(
        section.size
        for section in section_headers(elf)
        if section.type == SHT_PROGBITS and section.flags & SHF_ALLOC
    )
    if total == 0:
        # A used-0-bytes Flash line would read as a real measurement
        raise ValueError(f"{elf} has no allocated PROGBITS sections")
    return total


def print_summary(size_json: Path, partitions_csv: Path, firmware_elf: Path) -> None:
    """Print PlatformIO-shaped RAM and Flash one-liners.

    Failures are non-fatal: the build has already succeeded, we just couldn't
    summarize. Anomalies (missing region, unreadable ELF) warn; expected
    optional inputs (no size json, no partitions.csv) log at debug.
    """
    if not size_json.is_file():
        _LOGGER.debug("Skipping size summary: %s not found", size_json)
        return
    try:
        data = json.loads(size_json.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as e:
        _LOGGER.debug("Skipping size summary: %s", e)
        return
    if not isinstance(data, dict):
        _LOGGER.warning("Skipping size summary: unexpected json shape in %s", size_json)
        return

    layout = data.get("layout")
    regions = {
        entry.get("name"): entry
        for entry in (layout if isinstance(layout, list) else [])
        if isinstance(entry, dict)
    }
    # Every chip has one of these regions, so a warning here usually
    # means the esp_idf_size json schema changed
    ram_region = regions.get("DRAM") or regions.get("DIRAM") or regions.get("HP SRAM")
    if ram_region is None:
        _LOGGER.warning(
            "Skipping RAM summary: no DRAM/DIRAM/HP SRAM region in %s", size_json
        )
    elif (
        isinstance(ram_total := ram_region.get("total"), int)
        and ram_total > 0
        and isinstance(ram_used := ram_region.get("used"), int)
    ):
        print_size_line("RAM", ram_used, ram_total)
    else:
        _LOGGER.warning(
            "Skipping RAM summary: unusable region %s in %s", ram_region, size_json
        )

    # esp-idf-size >= 2.1 (IDF >= 6.0) reports the exact image size in
    # json2; older 1.x omits it, so derive the same figure from the ELF.
    flash_used = data.get("total_size")
    if not (isinstance(flash_used, int) and flash_used > 0):
        _LOGGER.debug("No total_size in %s, deriving from %s", size_json, firmware_elf)
        try:
            flash_used = _image_size_from_elf(firmware_elf)
        except (OSError, ValueError) as e:
            # The ELF must be present and well formed after a successful build
            _LOGGER.warning("Skipping Flash summary: %s", e)
            return
    try:
        app_size = _find_app_partition_size(partitions_csv)
    except (OSError, ValueError) as e:
        _LOGGER.debug("Skipping Flash summary: %s", e)
        return
    if app_size <= 0:
        _LOGGER.debug("Skipping Flash summary: app partition size is 0")
        return
    print_size_line("Flash", flash_used, app_size)
