"""Read a board's devicetree with Zephyr's own devicetree step."""

import contextlib
import importlib
import logging
from pathlib import Path
import pickle
import re
import subprocess
import sys
from types import ModuleType
from typing import Any

from esphome.core import CORE, EsphomeError

from . import zephyr_variant
from .const import KEY_BOARD_EDT_CACHE, KEY_ZEPHYR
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


def _build_edt(board: str) -> Any:
    """Run Zephyr's dts CMake module for `board` as its build does, with the SDK's
    compiler, and load the edt.pickle it writes. Raises _DtsReadError."""
    # build_workspace raises without a variant
    python, framework_path = get_build_paths(*build_workspace())
    zephyr_base = framework_path / "zephyr"
    # Installed when code generation started; this finds its folder
    sdk_path = install_toolchain(framework_path, zephyr_variant().toolchain)

    build_dir = CORE.relative_build_path(".zephyr_dts")
    # The app folder Zephyr takes an app.overlay from; the components' one is
    # written later, from what this devicetree says
    app_dir = build_dir / "app"
    app_dir.mkdir(parents=True, exist_ok=True)
    # Zephyr's configuration_files.cmake stops without one
    (app_dir / "prj.conf").touch()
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
    edt_pickle = build_dir / "zephyr" / "edt.pickle"
    # A run that writes none must not read an earlier run's
    edt_pickle.unlink(missing_ok=True)
    try:
        result = subprocess.run(  # noqa: S603
            cmd,
            capture_output=True,
            text=True,
            errors="replace",
            env=get_build_env(python, framework_path, sdk_path, None),
            cwd=framework_path,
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

    _load_edtlib(zephyr_base)
    try:
        with edt_pickle.open("rb") as f:
            # Written by Zephyr's own gen_edt.py just now
            return pickle.load(f)  # noqa: S301
    except (
        OSError,
        EOFError,
        pickle.UnpicklingError,
        AttributeError,
        ImportError,
        ValueError,
    ) as exc:
        raise _DtsReadError(f"can't read {edt_pickle}: {exc}") from exc


def _get_edt(board: str) -> Any:
    """The parsed devicetree of `board`, read once per board and build. Raises
    EsphomeError when it can't be read."""
    # Set with the variant; nrf52 has none
    if (cache := CORE.data[KEY_ZEPHYR].get(KEY_BOARD_EDT_CACHE)) is None:
        raise EsphomeError("This build has no Zephyr variant, so no devicetree to read")
    if board not in cache:
        try:
            cache[board] = _build_edt(board)
        except _DtsReadError as err:
            raise EsphomeError(
                f"Can't read the devicetree of board {board!r}: {err}"
            ) from err
    return cache[board]


def _natural_key(label: str) -> tuple[list[str | int], str]:
    """Numbers compare as numbers, so usart2 comes before usart10."""
    parts = [int(p) if p.isdigit() else p for p in re.split(r"(\d+)", label)]
    return parts, label


def _bus_node_labels(board: str, bus: str) -> list[str]:
    """Labels of the nodes whose binding says ``bus: <bus>``, enabled
    ones first; vendors name these nodes too differently for a label pattern."""
    edt = _get_edt(board)
    enabled: list[str] = []
    disabled: list[str] = []
    for node in edt.nodes:
        if bus in node.buses and node.labels:
            (enabled if node.status == "okay" else disabled).append(node.labels[0])

    result = sorted(set(enabled), key=_natural_key) + sorted(
        set(disabled) - set(enabled), key=_natural_key
    )
    _LOGGER.debug("Nodes with bus '%s' on board '%s': %s", bus, board, result)
    return result


def get_console_uart_label(board: str) -> str | None:
    """The label of the board's ``zephyr,console`` UART, which is UART0, or None."""
    node = _get_edt(board).chosen_node("zephyr,console")
    if node is None or not node.labels:
        return None
    return node.labels[0]


def get_uart_controller_labels(board: str) -> list[str]:
    """The board's UART labels, enabled ones first."""
    return _bus_node_labels(board, "uart")


def _discover_uart_node_labels(board: str) -> dict[str, str] | None:
    """UART0, UART1, ... mapped to the board's labels. UART0 is the console; the
    others follow by label, enabled ones first, so they are not the hardware
    numbers and can shift when a board file enables another UART."""
    console = get_console_uart_label(board)
    if console is None:
        return None
    others = [label for label in get_uart_controller_labels(board) if label != console]
    mapping = {"UART0": console}
    mapping.update({f"UART{i + 1}": label for i, label in enumerate(others)})
    return mapping


def resolve_uart_node_label(board: str, hw_uart: str) -> str:
    """The devicetree label of ``hw_uart`` ("UART0", "UART1", ...) on ``board``.
    Runs during code generation, so it raises EsphomeError."""
    mapping = _discover_uart_node_labels(board)
    if mapping is None:
        raise EsphomeError(
            f"Cannot determine the console UART for board '{board}': its devicetree "
            "has no zephyr,console UART"
        )
    label = mapping.get(hw_uart)
    if label is None:
        others = [v for k, v in mapping.items() if k != "UART0"]
        raise EsphomeError(
            f"Board '{board}' has no '{hw_uart}': besides its console "
            f"({mapping['UART0']}), its devicetree has {len(others)} other "
            f"UART(s): {', '.join(others) or 'none'}"
        )
    _LOGGER.info("%s on board '%s' is %s", hw_uart, board, label)
    return label
