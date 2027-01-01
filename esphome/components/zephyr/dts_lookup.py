"""Read a board's devicetree with Zephyr's own devicetree step."""

from collections.abc import Callable, Hashable
import contextlib
import hashlib
import importlib
import json
import logging
from pathlib import Path
import pickle
import re
import subprocess
import sys
from types import ModuleType
from typing import Any

import yaml

from esphome.core import CORE, EsphomeError
from esphome.helpers import write_file

from . import zephyr_variant
from .const import KEY_BOARD_EDT_CACHE, KEY_BOARD_LOOKUP_CACHE, KEY_ZEPHYR
from .framework import (
    build_workspace,
    get_build_env,
    get_build_paths,
    install_toolchain,
)

_LOGGER = logging.getLogger(__name__)

# Runs some of Zephyr's CMake modules without a full build
_PACKAGE_HELPER = Path("cmake") / "package_helper.cmake"
_DTS_STEP_TIMEOUT = 120
# Lines of stdout shown when a failing step wrote nothing to stderr
_STDOUT_TAIL_LINES = 10
# Zephyr's package helper writes this notice to stderr on every run
_LOADING_NOTICE = "Loading Zephyr module(s)"
# Zephyr's lists of the step's input files: the devicetree sources with every file
# they include, and the bindings used
_DTS_DEPS = "zephyr.dts.d"
_BINDINGS_USED = "dts_bindings_used.txt"
# A path's escapes in zephyr.dts.d: "\ ", "\#" and "$$"
_MAKE_ESCAPE = re.compile(r"\\([ #])|\$\$")
# Zephyr's record of the run, with the board's folders: their board.yml and the
# revision.cmake pick the revision, and so the board's overlay files
_BUILD_INFO = "build_info.yml"
# CMake files of the board's main folder that Zephyr includes before its dts module
_BOARD_CMAKE = ("revision.cmake", "pre_dt_board.cmake")
# Writes edt.pickle; Zephyr's build reruns the step when it changes too
_GEN_EDT = Path("scripts") / "dts" / "gen_edt.py"
# The arguments of the last run that finished; written last, so its presence means
# edt.pickle is complete
_RUN_ARGS = "esphome_dts_args.json"
# Its list of the run's input files
_INPUTS = "inputs"


class _DtsReadError(Exception):
    """Why a board's devicetree couldn't be read."""


def _load_edtlib(zephyr_base: Path) -> ModuleType:
    """Import the workspace's own edtlib, which edt.pickle's classes come from.
    Raises _DtsReadError."""
    bundled = (zephyr_base / "scripts" / "dts" / "python-devicetree" / "src").resolve()
    if not bundled.is_dir():
        raise _DtsReadError(f"the workspace has no devicetree library in {bundled}")
    # Another workspace's copy may be loaded already
    for key in [
        k for k in sys.modules if k == "devicetree" or k.startswith("devicetree.")
    ]:
        del sys.modules[key]
    sys.path.insert(0, str(bundled))
    importlib.invalidate_caches()
    try:
        return importlib.import_module("devicetree.edtlib")
    except ImportError as exc:
        raise _DtsReadError(f"can't load edtlib from {bundled}: {exc}") from exc
    finally:
        # Only needed for the import; the modules stay loaded
        with contextlib.suppress(ValueError):
            sys.path.remove(str(bundled))


def _reuse_or_build_edt(board: str) -> Any:
    """Run Zephyr's dts CMake module for `board` as its build does, with the SDK's
    compiler, and load the edt.pickle it writes; the last run's when none of its
    inputs changed. Raises _DtsReadError."""
    # build_workspace raises without a variant
    python, framework_path = get_build_paths(*build_workspace())
    zephyr_base = framework_path / "zephyr"
    # Code generation installs the workspace and toolchain before any lookup;
    # this finds the SDK's folder
    sdk_path = install_toolchain(framework_path, zephyr_variant().toolchain)

    # CMake runs in the workspace, so a relative path would point there
    build_dir = CORE.relative_build_path(".zephyr_dts").absolute()
    # The app folder Zephyr takes an app.overlay from; the components' one is
    # written later, from what this devicetree says
    app_dir = build_dir / "app"
    cmd = [
        str(python.with_name(f"cmake{python.suffix}")),
        f"-DBOARD={board}",
        f"-DWEST_PYTHON={python}",
        "-S",
        str(app_dir),
        "-B",
        str(build_dir),
        "-DMODULES=dts",
        "-P",
        str(zephyr_base / _PACKAGE_HELPER),
    ]
    env = get_build_env(python, framework_path, sdk_path, None)
    # Zephyr reads many of its settings from the environment; a hash, since it
    # may hold secrets
    env_hash = hashlib.sha256(json.dumps(sorted(env.items())).encode()).hexdigest()
    run_args = {"cmd": cmd, "env": env_hash}
    out_dir = build_dir / "zephyr"
    edt_pickle = out_dir / "edt.pickle"
    args_file = build_dir / _RUN_ARGS
    # Before unpickling: edt.pickle's classes come from the workspace's edtlib
    _load_edtlib(zephyr_base)

    watched = [
        framework_path / "zephyr" / _GEN_EDT,
        # The project filter: an added project can add a devicetree root
        framework_path / ".west" / "config",
    ]
    if aliases := env.get("ZEPHYR_BOARD_ALIASES"):
        # Zephyr's boards.cmake includes it; CMake runs in the workspace
        watched.append(framework_path / aliases)
    if (
        reason := _rerun_reason(out_dir, app_dir, args_file, run_args, watched)
    ) is None:
        try:
            return _read_edt(edt_pickle)
        except _DtsReadError as err:
            reason = str(err)
    # Seconds on a slow machine, so the user sees why
    _LOGGER.info("Reading the devicetree of board %s: %s", board, reason)
    try:
        # A run that doesn't finish must leave nothing to reuse or read
        args_file.unlink(missing_ok=True)
        edt_pickle.unlink(missing_ok=True)
        app_dir.mkdir(parents=True, exist_ok=True)
        # Zephyr's configuration_files.cmake stops without one
        (app_dir / "prj.conf").touch()
    except OSError as exc:
        raise _DtsReadError(f"can't prepare the run: {exc}") from exc
    _run_dts_step(cmd, env, framework_path)
    edt = _read_edt(edt_pickle)
    try:
        inputs = [str(path) for path in _input_files(out_dir, app_dir)]
    except (OSError, ValueError) as err:
        # Only costs the next build a rerun
        _LOGGER.warning(
            "Can't list the devicetree step's input files (%s); the next build "
            "reads the devicetree again",
            err,
        )
        return edt
    try:
        # The input list too: a file that is gone has no time to compare
        write_file(args_file, json.dumps({**run_args, _INPUTS: inputs}))
    except EsphomeError as err:
        # Only costs the next build a rerun
        _LOGGER.warning(
            "%s (%s); the next build reads the devicetree again", err, err.__cause__
        )
    return edt


def _run_dts_step(cmd: list[str], env: dict[str, str], cwd: Path) -> None:
    """Run Zephyr's dts CMake module. Raises _DtsReadError."""
    try:
        result = subprocess.run(  # noqa: S603
            cmd,
            capture_output=True,
            text=True,
            errors="replace",
            env=env,
            cwd=cwd,
            check=False,
            timeout=_DTS_STEP_TIMEOUT,
        )
    except subprocess.TimeoutExpired as exc:
        raise _DtsReadError("Zephyr's devicetree step timed out") from exc
    except OSError as exc:
        raise _DtsReadError(f"can't run CMake: {exc}") from exc
    stderr = "\n".join(
        line
        for line in result.stderr.splitlines()
        if not line.startswith(_LOADING_NOTICE)
    ).strip()
    if result.returncode != 0:
        # CMake's errors go to stderr, its STATUS messages to stdout
        detail = stderr or "\n".join(
            result.stdout.strip().splitlines()[-_STDOUT_TAIL_LINES:]
        )
        raise _DtsReadError(detail or f"CMake exit code {result.returncode}")
    if stderr:
        # The devicetree's warnings; the firmware build prints them again
        _LOGGER.debug("Zephyr's devicetree step: %s", stderr)


def _read_edt(edt_pickle: Path) -> Any:
    """Unpickle the EDT that Zephyr's gen_edt.py wrote. Raises _DtsReadError."""
    try:
        with edt_pickle.open("rb") as f:
            # Written by Zephyr's own gen_edt.py
            return pickle.load(f)  # noqa: S301
    except Exception as exc:  # noqa: BLE001
        # Any failure means the file can't be used; pickle raises many types
        raise _DtsReadError(f"can't read {edt_pickle}: {exc}") from exc


def _input_files(out_dir: Path, app_dir: Path) -> list[Path]:
    """The step's input files, from the lists Zephyr wrote; a relative source is
    relative to `app_dir`, where the preprocessor runs. Raises OSError or
    ValueError."""
    # Make syntax: "target: dep dep \<newline> dep"; in a path a space is "\ ", "#" is
    # "\#" and "$" is "$$"
    deps = (out_dir / _DTS_DEPS).read_text(encoding="utf-8")
    target, *sources = re.split(r"(?<!\\)\s+", deps.replace("\\\n", " ").strip())
    if not target.endswith(":") or not sources:
        raise ValueError(f"{_DTS_DEPS} lists no sources")
    bindings = (out_dir / _BINDINGS_USED).read_text(encoding="utf-8").splitlines()
    board_dirs = _board_dirs(out_dir.parent / _BUILD_INFO)
    # Zephyr only reads the main folder's, and only when they exist
    board_cmake = [
        path for name in _BOARD_CMAKE if (path := board_dirs[0] / name).is_file()
    ]
    return [
        *(app_dir / _MAKE_ESCAPE.sub(lambda m: m[1] or "$", s) for s in sources),
        *(Path(b) for b in bindings if b),
        *(d / "board.yml" for d in board_dirs),
        *board_cmake,
    ]


def _board_dirs(build_info: Path) -> list[Path]:
    """The board's folders, main one first, from Zephyr's build_info.yml. Raises
    OSError or ValueError."""
    try:
        dirs = yaml.safe_load(build_info.read_text(encoding="utf-8"))["cmake"]["board"][
            "path"
        ]
    except (yaml.YAMLError, TypeError, KeyError) as err:
        raise ValueError(f"{_BUILD_INFO} lists no board folder: {err!r}") from err
    if (
        not isinstance(dirs, list)
        or not dirs
        or not all(isinstance(d, str) for d in dirs)
    ):
        raise ValueError(f"{_BUILD_INFO} lists no board folder")
    return [Path(d) for d in dirs]


def _rerun_reason(
    out_dir: Path,
    app_dir: Path,
    args_file: Path,
    run_args: dict[str, Any],
    watched: list[Path],
) -> str | None:
    """Why the last run's edt.pickle can't be reused: other arguments or
    environment, an input file added or gone, or one of them or `watched` newer
    than it. None when it can."""
    try:
        saved = json.loads(args_file.read_text(encoding="utf-8"))
    except FileNotFoundError:
        return "no finished earlier run"
    except (OSError, ValueError) as err:
        return f"can't read {args_file}: {err}"
    if (
        not isinstance(saved, dict)
        or saved.keys() != {*run_args, _INPUTS}
        or not isinstance(saved[_INPUTS], list)
        or not all(isinstance(path, str) for path in saved[_INPUTS])
    ):
        return f"{args_file} has unexpected contents"
    if saved["cmd"] != run_args["cmd"]:
        return "the board or CMake arguments changed"
    if saved["env"] != run_args["env"]:
        return "the environment changed"
    try:
        built = (out_dir / "edt.pickle").stat().st_mtime_ns
        inputs = _input_files(out_dir, app_dir)
    except (OSError, ValueError) as err:
        return f"the last run's output is incomplete: {err}"
    # Such as a revision.cmake added or deleted
    if changed := {str(path) for path in inputs}.symmetric_difference(saved[_INPUTS]):
        return f"input files added or gone: {', '.join(sorted(changed))}"
    for path in (*inputs, *watched):
        try:
            # Equal counts as changed: a coarse clock can't order them
            if path.stat().st_mtime_ns >= built:
                return f"{path} changed"
        except OSError as err:
            return f"can't check {path}: {err}"
    return None


def _get_edt(board: str) -> Any:
    """The parsed devicetree of `board`, read once per board and build. Raises
    EsphomeError when it can't be read."""
    # Set with the variant; nrf52 has none
    if (cache := CORE.data[KEY_ZEPHYR].get(KEY_BOARD_EDT_CACHE)) is None:
        raise EsphomeError("This build has no Zephyr variant, so no devicetree to read")
    if board not in cache:
        try:
            cache[board] = _reuse_or_build_edt(board)
        except _DtsReadError as err:
            raise EsphomeError(
                f"Can't read the devicetree of board {board!r}: {err}"
            ) from err
    return cache[board]


def _cached_for_board[T](board: str, name: Hashable, build: Callable[[], T]) -> T:
    """`build()`'s result for `board`, worked out once per board and build; nothing
    is kept when it raises. `name` tells the lookups apart, with their arguments."""
    cache = CORE.data[KEY_ZEPHYR].setdefault(KEY_BOARD_LOOKUP_CACHE, {})
    if (key := (board, name)) not in cache:
        cache[key] = build()
    return cache[key]


def _natural_key(label: str) -> tuple[list[str | int], str]:
    """Numbers compare as numbers, so usart2 comes before usart10."""
    parts = [int(p) if p.isdigit() else p for p in re.split(r"(\d+)", label)]
    return parts, label


def _bus_node_labels(board: str, bus: str) -> list[str]:
    """Labels of the nodes whose binding says ``bus: <bus>``, enabled ones first;
    vendors name these nodes too differently for a label pattern. Read once per
    board, with one warning for the nodes ESPHome can't name."""
    return _cached_for_board(
        board, ("bus", bus), lambda: _scan_bus_node_labels(board, bus)
    )


def _scan_bus_node_labels(board: str, bus: str) -> list[str]:
    edt = _get_edt(board)
    enabled: list[str] = []
    disabled: list[str] = []
    unlabeled: list[str] = []
    for node in edt.nodes:
        if bus not in node.buses:
            continue
        if not node.labels:
            unlabeled.append(node.path)
            continue
        (enabled if node.status == "okay" else disabled).append(node.labels[0])
    if unlabeled:
        # Such as a zephyr,console set by path; Zephyr's own boards use labels
        chosen: dict[str, list[str]] = {}
        for name, node in edt.chosen_nodes.items():
            chosen.setdefault(node.path, []).append(name)
        _LOGGER.warning(
            "Board '%s': ESPHome can't use these %s nodes, which have no label: %s",
            board,
            bus,
            ", ".join(
                f"{path} ({', '.join(chosen[path])})" if path in chosen else path
                for path in unlabeled
            ),
        )

    result = sorted(set(enabled), key=_natural_key) + sorted(
        set(disabled) - set(enabled), key=_natural_key
    )
    _LOGGER.debug("Nodes with bus '%s' on board '%s': %s", bus, board, result)
    return result


def _find_node_ref_by_compat(board: str, compat: str) -> str | None:
    """The first ``compat`` node as ``&`` takes it, enabled or not: a labelled one's
    label, else the first one's ``{path}``, or None if the board has no such node. Read
    once per board."""

    def build() -> str | None:
        nodes = [n for n in _get_edt(board).nodes if compat in n.compats]
        node = next((n for n in nodes if n.labels), nodes[0] if nodes else None)
        return None if node is None else _node_ref(node)

    return _cached_for_board(board, ("compat", compat), build)


def _node_ref(node: Any) -> str:
    """``node`` as ``&`` takes it: its first label, else ``{path}``."""
    return node.labels[0] if node.labels else f"{{{node.path}}}"


def get_rng_node_ref(board: str, compat: str) -> str | None:
    """The board's RNG as ``&`` takes it: the ``zephyr,entropy`` node, else the first
    ``compat`` node, labelled ones first, which SoC files may ship disabled. An
    unlabelled node comes as ``{path}``."""

    def build() -> str | None:
        node = _get_edt(board).chosen_node("zephyr,entropy")
        if node is not None:
            return _node_ref(node)
        return _find_node_ref_by_compat(board, compat)

    return _cached_for_board(board, ("rng", compat), build)


def get_watchdog_node_label(board: str) -> tuple[str | None, bool]:
    """``(label, already_working)`` for the board's watchdog, read once per board.

    The watchdog0 alias wins, even disabled, unless the variant's compatible_watchdogs
    leaves it out: some boards alias a window watchdog too short for hal.cpp. Otherwise
    the first listed one, enabled first. With already_working True the label may be
    None, as nothing needs it; with it False, None means no usable watchdog, which a
    caller enabling one must report."""
    return _cached_for_board(board, "watchdog", lambda: _find_watchdog(board))


def _find_watchdog(board: str) -> tuple[str | None, bool]:
    edt = _get_edt(board)
    compatible = zephyr_variant().compatible_watchdogs
    aliased = None
    unlisted = None
    for node in edt.nodes:
        if "watchdog0" not in node.aliases:
            continue
        # An alias to a watchdog the variant doesn't list counts as no alias
        if node.matching_compat not in compatible:
            unlisted = node
        elif node.status == "okay":
            return (node.labels[0] if node.labels else None), True
        else:
            aliased = node
    # The board's own choice, though disabled, before any guess
    if aliased is not None and aliased.labels:
        return aliased.labels[0], False
    watchdogs = [
        node for node in edt.nodes if node.labels and node.matching_compat in compatible
    ]
    # Enabled ones first; sort() keeps devicetree order otherwise
    watchdogs.sort(key=lambda node: node.status != "okay")
    label = watchdogs[0].labels[0] if watchdogs else None
    replaced = aliased if aliased is not None else unlisted
    if replaced is not None:
        _LOGGER.warning(
            "Board '%s': its watchdog0 alias names %s, which %s; using %s instead",
            board,
            replaced.path,
            "is disabled and has no label to enable it by"
            if aliased is not None
            else f"is {replaced.matching_compat}, not in the variant's "
            "compatible_watchdogs",
            label or "no watchdog",
        )
    return label, False


def get_console_uart_label(board: str) -> str | None:
    """The label of the board's ``zephyr,console`` UART, or None."""
    node = _get_edt(board).chosen_node("zephyr,console")
    if node is None or not node.labels:
        return None
    return node.labels[0]


def get_uart_controller_labels(board: str) -> list[str]:
    """The board's UART labels, enabled ones first."""
    return _bus_node_labels(board, "uart")


def _discover_uart_node_labels(board: str) -> dict[str, str]:
    """The board's UART labels by ESPHome name, the label in upper case. USB_CDC is
    also the first CDC ACM UART, enabled ones first, so it is the one name that can
    move when an overlay enables another CDC ACM UART."""

    def build() -> dict[str, str]:
        labels = get_uart_controller_labels(board)
        cdc_acm = {
            node.labels[0]
            for node in _get_edt(board).compat2nodes.get("zephyr,cdc-acm-uart", [])
            if node.labels
        }
        mapping = {label.upper(): label for label in labels}
        if (usb_cdc := next((x for x in labels if x in cdc_acm), None)) is not None:
            mapping = {"USB_CDC": usb_cdc, **mapping}
        return mapping

    return _cached_for_board(board, "uart_map", build)


def resolve_uart_node_label(board: str, hw_uart: str) -> str:
    """The devicetree label of ``hw_uart`` ("USART2", "LPUART1", ...) on ``board``.
    Runs during code generation, so it raises EsphomeError."""
    mapping = _discover_uart_node_labels(board)
    if (label := mapping.get(hw_uart.upper())) is None:
        raise EsphomeError(
            f"Board '{board}' has no '{hw_uart}': its devicetree has "
            f"{len(set(mapping.values()))} UART(s): {', '.join(mapping) or 'none'}"
        )
    _LOGGER.debug("%s on board '%s' is %s", hw_uart, board, label)
    return label
