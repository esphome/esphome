"""Tiny cross-platform build steps invoked from the generated ninja file.

Plain script (not ``python -m``): it runs from ninja with whatever Python
started esphome and must not depend on the package being importable.

Subcommands:
    ar <ar-binary> <archive> <rspfile>   remove stale archive, then ``ar rcs``
    copy <src> <dst>                     copy a file
    link_word_data <map> -- <link command...>
                                         ESP8266 link with word-only data in
                                         IRAM, relinked into DRAM on overflow

The ar rspfile carries one object path per line (the generating rule must
use ``$in_newline``, never ``$in``).
"""

from pathlib import Path
import re
import shutil
import subprocess
import sys


def _read_rspfile(rspfile: str) -> list[str]:
    r"""The object paths listed in ``rspfile``, unquoted.

    GNU ar treats backslashes in response files as escapes (corrupts
    Windows paths), so the caller expands the list into argv; strip the
    simple surrounding quote ninja adds to special paths, then undo
    ninja's POSIX escape for an embedded quote ('a'\\''b.o' -> a'b.o).
    """
    return [
        line[1:-1].replace("'\\''", "'")
        if len(line) >= 2 and line[0] == line[-1] and line[0] in "'\""
        else line
        for line in Path(rspfile).read_text(encoding="utf-8").splitlines()
        if line
    ]


def _run_ar(ar: str, archive: str, rspfile: str) -> int:
    # Remove first: ``ar rcs`` replaces members but never drops ones whose
    # source was removed from the build, which would leak stale objects.
    Path(archive).unlink(missing_ok=True)
    objects = _read_rspfile(rspfile)
    if not objects:
        # An empty archive would "succeed" here and fail far away at link
        print(f"ar: no objects listed in {rspfile} for {archive}", file=sys.stderr)
        return 1
    # Batch by argv length: expanding the rspfile gives back the Windows
    # 32767-char command-line limit it existed to avoid. "rcs" creates,
    # "qs" appends; the s keeps the symbol index explicit on every ar.
    op = "rcs"
    ok = False
    try:
        while objects:
            batch = [objects.pop(0)]
            batch_len = len(batch[0])
            while objects and batch_len + len(objects[0]) < 25000:
                batch_len += len(objects[0]) + 1
                batch.append(objects.pop(0))
            rc = subprocess.run(
                [ar, op, archive, *batch], check=False, close_fds=False
            ).returncode
            if rc != 0:
                return rc
            op = "qs"
        ok = True
        return 0
    finally:
        if not ok:
            # Any failure (bad exit, missing ar binary, interrupt) must not
            # leave a truncated archive behind
            Path(archive).unlink(missing_ok=True)


def _run_copy(src: str, dst: str) -> int:
    try:
        shutil.copyfile(src, dst)
    except OSError as err:
        # Never leave a partially written output (e.g. a firmware image);
        # SameFileError means dst IS src, where unlinking destroys the input
        if not isinstance(err, shutil.SameFileError):
            Path(dst).unlink(missing_ok=True)
        print(f"copy: {src} -> {dst} failed: {err}", file=sys.stderr)
        return 1
    return 0


_IRAM_REGION = "iram1_0_seg"
# "will not fit in region `iram1_0_seg'" or "region `iram1_0_seg' overflowed by N bytes"
_IRAM_OVERFLOW_RE = re.compile(rf"region [`']{_IRAM_REGION}'")
# ld --print-memory-usage rows: "iram1_0_seg:  26 KB  32 KB  81.25%"
_USAGE_RE = re.compile(
    r"^\s*(\w+_seg):\s+(\d+) ([KMG]?B)\s+(\d+) ([KMG]?B)\s+[\d.]+%$", re.MULTILINE
)
_UNITS = {"B": 1, "KB": 1024, "MB": 1024**2, "GB": 1024**3}
# Input section in the map; ld wraps names longer than its column onto their own line
_WORD_DATA_MAP_RE = re.compile(
    r"^ \.iram\.word_data\s*\n?\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)", re.MULTILINE
)
# Sections gc-sections discarded are listed before this header
_MAP_LAYOUT_HEADER = "Linker script and memory map"
# DRAM ends below it; testing mode grows iram1_0_seg past the 64 KB of real IRAM
_IRAM_START = 0x40100000


# The patched common script arduino8266.py writes into ld/word_iram and ld/word_dram
_WORD_DATA_SCRIPT = "local.eagle.app.v6.common.ld"


def _link(kind: str, cmd: list[str]) -> tuple[int, str]:
    script = Path("ld") / f"word_{kind}" / _WORD_DATA_SCRIPT
    if not script.is_file():
        # ld skips a missing -L dir and would place the data as an orphan section
        return 1, f"ESP8266 word data: {script} is missing\n"
    argv = [cmd[0], f"-Lld/word_{kind}", "-Wl,--print-memory-usage", *cmd[1:]]
    proc = subprocess.run(
        argv, capture_output=True, text=True, errors="replace", check=False
    )
    return proc.returncode, proc.stdout + proc.stderr


def _run_link_word_data(map_file: str, cmd: list[str]) -> int:
    rc, out = _link("iram", cmd)
    overflowed = rc != 0 and bool(_IRAM_OVERFLOW_RE.search(out))
    if overflowed:
        rc, out = _link("dram", cmd)
    usage = {
        m.group(1): int(m.group(2)) * _UNITS[m.group(3)]
        for m in _USAGE_RE.finditer(out)
    }
    for line in out.splitlines():
        if not (_USAGE_RE.match(line) or line.startswith("Memory region")):
            print(line)
    if rc != 0:
        return rc
    try:
        map_text = Path(map_file).read_text(encoding="utf-8", errors="replace")
    except OSError as err:
        print(f"ESP8266 word data: cannot read {map_file}: {err}", file=sys.stderr)
        return 0
    _, _, layout = map_text.partition(_MAP_LAYOUT_HEADER)
    in_iram = in_dram = 0
    for m in _WORD_DATA_MAP_RE.finditer(layout):
        size = int(m.group(2), 16)
        if int(m.group(1), 16) >= _IRAM_START:
            in_iram += size
        else:
            in_dram += size
    if in_dram and not overflowed:
        # The IRAM script puts it at the end of .text1: anywhere else is a wrong placement
        print(
            f"ESP8266 word data: {in_dram} B linked outside IRAM without an overflow",
            file=sys.stderr,
        )
        return 1
    used = f" ({usage[_IRAM_REGION]} B used)" if _IRAM_REGION in usage else ""
    if in_iram:
        print(f"ESP8266 word data: moved {in_iram} B to IRAM{used}")
    if in_dram:
        print(f"ESP8266 word data: kept {in_dram} B in DRAM: IRAM overflowed{used}")
    elif overflowed and not in_iram:
        print(f"ESP8266 word data: relinked after an {_IRAM_REGION} overflow{used}")
    return 0


# mode -> (handler, expected operand count); surplus argv means a
# mis-specified ninja rule and must error, not silently drop operands
_MODES = {"ar": (_run_ar, 3), "copy": (_run_copy, 2)}


def main() -> int:
    mode = sys.argv[1] if len(sys.argv) > 1 else ""
    if mode == "link_word_data":
        args = sys.argv[2:]
        if len(args) < 3 or args[1] != "--":
            print("build_tool link_word_data: bad arguments", file=sys.stderr)
            return 1
        return _run_link_word_data(args[0], args[2:])
    if entry := _MODES.get(mode):
        handler, argc = entry
        args = sys.argv[2:]
        if len(args) != argc:
            print(
                f"build_tool {mode}: expected {argc} arguments, got {len(args)}",
                file=sys.stderr,
            )
            return 1
        return handler(*args)
    print(f"unknown build_tool mode: {mode}", file=sys.stderr)
    return 1


if __name__ == "__main__":  # pragma: no cover
    sys.exit(main())
