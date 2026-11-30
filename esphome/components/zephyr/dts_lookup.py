"""Read a board's devicetree from the installed Zephyr workspace."""

import locale
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
from typing import Any

import yaml

from esphome.core import CORE
from esphome.framework_helpers import get_python_env_executable_path

from .const import KEY_CPP_PATH, KEY_DTS_ROOTS, KEY_ZEPHYR
from .framework import get_python_env_path

# A line of zephyr_module.py's settings file, read as zephyr_module.cmake reads it
_SETTING_RE = re.compile(r'"(.*)":"(.*)"')


class _DtsReadError(Exception):
    """Why a board's devicetree couldn't be read."""


def _run(cmd: list[str], label: str, timeout: int, **kwargs: Any) -> str:
    """Run `cmd` and return its output, read as UTF-8 as dtlib reads it; raise
    _DtsReadError naming `label` when it fails, times out, can't start or writes
    something that isn't UTF-8."""
    # Bytes, so a failure is reported even when its output isn't UTF-8
    try:
        result = subprocess.run(  # noqa: S603
            cmd, capture_output=True, check=False, timeout=timeout, **kwargs
        )
    except subprocess.TimeoutExpired as exc:
        raise _DtsReadError(f"{label} timed out") from exc
    except OSError as exc:
        raise _DtsReadError(f"{label} failed: {exc}") from exc
    if result.returncode != 0:
        # All of it, in the host's encoding as text mode read it: gcc puts its
        # error first, a Python traceback last
        encoding = locale.getpreferredencoding(False)
        stderr = result.stderr.decode(encoding, errors="replace").strip()
        raise _DtsReadError(
            f"{label} failed: {stderr or f'exit code {result.returncode}'}"
        )
    try:
        out = result.stdout.decode("utf-8")
    except UnicodeDecodeError as exc:
        raise _DtsReadError(f"{label} output isn't UTF-8: {exc}") from exc
    # Universal newlines, as text mode gave and dtlib's open() reads
    return out.replace("\r\n", "\n").replace("\r", "\n")


def _cpp_command(
    cpp: str, include_dirs: list[str], source_files: list[Path], empty_file: Path
) -> list[str]:
    """Zephyr's zephyr_dt_preprocess() command, shared by the real run and the
    candidate check: the sources are included into an empty file."""
    cmd = [cpp, "-x", "assembler-with-cpp", "-nostdinc"]
    for d in include_dirs:
        cmd += ["-isystem", d]
    for f in source_files:
        cmd += ["-include", str(f)]
    # -undef is Zephyr's NOSYSDEF_CFLAG: no host macros such as linux=1. No -P:
    # Zephyr keeps the linemarkers so dtlib's errors name the real file
    cmd += ["-undef", "-D__DTS__", "-E", str(empty_file)]
    return cmd


def _preprocess_dts_file(
    source_files: list[Path], zephyr_base: Path, board_dir: Path
) -> str:
    """Run the C preprocessor over `source_files` as Zephyr's devicetree build does.
    Raises _DtsReadError on failure."""
    cpp = _find_cpp()
    include_dirs = _get_dts_include_paths(zephyr_base, board_dir)
    empty_file = zephyr_base / "misc" / "empty_file.c"
    return _run(_cpp_command(cpp, include_dirs, source_files, empty_file), "cpp", 30)


def _cpp_candidate_problem(path: str) -> str | None:
    """Why `path` can't run the command, or None when it can. On macOS, cpp is a
    clang alias that fails it with a file argument."""
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "empty_file.c"
        src.write_text("")
        try:
            result = subprocess.run(  # noqa: S603
                _cpp_command(path, [], [], src),
                capture_output=True,
                text=True,
                errors="replace",
                check=False,
                timeout=10,
            )
        except subprocess.TimeoutExpired:
            return "timed out"
        except OSError as exc:
            return str(exc)
    if result.returncode == 0:
        return None
    return result.stderr.strip() or f"exit code {result.returncode}"


def _find_cpp() -> str:
    """The first working cpp, gcc or cc on PATH, found once per build. Raises
    _DtsReadError with why each one on PATH failed.

    Zephyr runs the SDK's compiler, which is installed only when the firmware is
    built, after code generation has read the devicetree."""
    zd = CORE.data[KEY_ZEPHYR]
    if zd[KEY_CPP_PATH] == "":
        problems = []
        for name in ("cpp", "gcc", "cc"):
            if (path := shutil.which(name)) is None:
                continue
            if (problem := _cpp_candidate_problem(path)) is None:
                zd[KEY_CPP_PATH] = path
                break
            problems.append(f"{path}: {problem}")
        else:
            raise _DtsReadError(
                "No working C preprocessor (cpp, gcc or cc) found in PATH"
                + "".join(f"; {p}" for p in problems)
            )
    return zd[KEY_CPP_PATH]


def _module_dts_roots(zephyr_base: Path) -> list[Path]:
    """The DTS roots the workspace's modules set, in the build's order, from Zephyr's
    own zephyr_module.py. Raises _DtsReadError on failure."""
    workspace = zephyr_base.parent
    python = get_python_env_executable_path(get_python_env_path(workspace), "python")
    with tempfile.TemporaryDirectory() as tmp:
        settings = Path(tmp) / "zephyr_settings.txt"
        cmd = [
            str(python),
            str(zephyr_base / "scripts" / "zephyr_module.py"),
            "--zephyr-base",
            str(zephyr_base),
            "--settings-out",
            str(settings),
        ]
        _run(cmd, "zephyr_module.py", 60, cwd=zephyr_base)
        try:
            lines = settings.read_text(encoding="utf-8").splitlines()
        except OSError as exc:
            raise _DtsReadError(f"zephyr_module.py wrote no settings: {exc}") from exc
    return [
        Path(m.group(2))
        for line in lines
        if not line.startswith("#")
        and (m := _SETTING_RE.fullmatch(line))
        and m.group(1) == "DTS_ROOT"
    ]


def _arch_names(zephyr_base: Path) -> list[str]:
    """The architectures in `arch/archs.yml`, in the reverse order hwm_v2.cmake gives
    the devicetree. Raises _DtsReadError when the file can't be read."""
    archs_yml = zephyr_base / "arch" / "archs.yml"
    try:
        doc = yaml.safe_load(archs_yml.read_text(encoding="utf-8"))
        names = [arch["name"] for arch in doc["archs"]]
    except (OSError, UnicodeDecodeError, yaml.YAMLError, KeyError, TypeError) as exc:
        raise _DtsReadError(f"can't read the architectures in {archs_yml}") from exc
    return names[::-1]


def _dts_roots(zephyr_base: Path, board_dir: Path) -> list[Path]:
    """The DTS roots as Zephyr's pre_dt.cmake orders them, once per board and build:
    the module ones, the board folder, then zephyr/. ESPHome's build folder and its
    library modules add none."""
    cache = CORE.data[KEY_ZEPHYR][KEY_DTS_ROOTS]
    if (key := str(board_dir)) not in cache:
        roots: list[Path] = []
        for root in [*_module_dts_roots(zephyr_base), board_dir, zephyr_base]:
            if (real := root.resolve()) not in roots:
                roots.append(real)
        cache[key] = roots
    return cache[key]


def _get_dts_include_paths(zephyr_base: Path, board_dir: Path) -> list[str]:
    """The preprocessor's include folders under each DTS root, as pre_dt.cmake finds
    them."""
    subpaths = [
        "include",
        "include/zephyr",
        "dts/common",
        "dts/vendor",
        *(f"dts/{arch}" for arch in _arch_names(zephyr_base)),
        "dts",
    ]
    return [
        str(full)
        for root in _dts_roots(zephyr_base, board_dir)
        for sub in subpaths
        if (full := (root / sub).resolve()).exists()
    ]
