"""Tests for reading a board's devicetree with Zephyr's own devicetree step."""

from collections.abc import Callable
import logging
from pathlib import Path
import pickle
import subprocess
import sys
from types import ModuleType, SimpleNamespace
from typing import Any

import pytest

from esphome.components.zephyr import dts_lookup
from esphome.components.zephyr.const import KEY_BOARD_EDT_CACHE, KEY_ZEPHYR
from esphome.components.zephyr.dts_lookup import (
    _DtsReadError,
    _get_edt,
    _load_edtlib,
    get_console_uart_label,
    get_uart_controller_labels,
    resolve_uart_node_label,
)
from esphome.components.zephyr.variants import ZEPHYR_MAINLINE
from esphome.core import CORE, EsphomeError

BOARD = "xiao_stm32c5"
TOOLCHAIN = "arm-zephyr-eabi"
SDK = Path("/sdk")
# What package_helper writes to stderr on every run
NOTICE = "Loading Zephyr module(s) (Zephyr base): zephyr_default:dts\n"


class _Step:
    """Fakes for the workspace, the toolchain and the CMake run of Zephyr's dts step."""

    def __init__(self, tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
        self.workspace = tmp_path / "frameworks" / "zephyr-v4.5.0"
        self.python = tmp_path / "penvs" / "zephyr-v4.5.0" / "bin" / "python"
        self.calls: list[tuple[list[str], dict[str, Any]]] = []
        self.edtlib_bases: list[Path] = []
        self.installed: list[tuple[Path, str]] = []
        # What the run does: write this pickle, return this process
        self.edt: Any = {"nodes": 1}
        self.result = subprocess.CompletedProcess([], 0, stdout="", stderr="")
        self.raises: Exception | None = None
        CORE.build_path = tmp_path / "build"
        CORE.config_path = tmp_path / "test.yaml"
        monkeypatch.setattr(
            dts_lookup, "zephyr_variant", lambda: SimpleNamespace(toolchain=TOOLCHAIN)
        )
        monkeypatch.setattr(
            dts_lookup, "build_workspace", lambda: (ZEPHYR_MAINLINE, "v4.5.0")
        )
        monkeypatch.setattr(
            dts_lookup, "get_build_paths", lambda *_: (self.python, self.workspace)
        )
        monkeypatch.setattr(dts_lookup, "install_toolchain", self._install)
        monkeypatch.setattr(dts_lookup, "_load_edtlib", self.edtlib_bases.append)
        monkeypatch.setattr(subprocess, "run", self._run)

    def _install(self, framework_path: Path, toolchain: str) -> Path:
        self.installed.append((framework_path, toolchain))
        return SDK

    def _run(self, cmd: list[str], **kwargs: Any) -> subprocess.CompletedProcess:
        self.calls.append((cmd, kwargs))
        if self.raises is not None:
            raise self.raises
        if self.edt is not None:
            out = Path(cmd[cmd.index("-B") + 1]) / "zephyr"
            out.mkdir(parents=True, exist_ok=True)
            data = self.edt if isinstance(self.edt, bytes) else pickle.dumps(self.edt)
            (out / "edt.pickle").write_bytes(data)
        return self.result


@pytest.fixture
def step(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> _Step:
    CORE.data[KEY_ZEPHYR] = {KEY_BOARD_EDT_CACHE: {}}
    return _Step(tmp_path, monkeypatch)


def test_get_edt_runs_zephyrs_dts_step(step: _Step) -> None:
    """package_helper runs the dts module as the build does, with the SDK's compiler."""
    assert _get_edt(BOARD) == {"nodes": 1}

    build_dir = CORE.relative_build_path(".zephyr_dts")
    [(cmd, kwargs)] = step.calls
    assert cmd == [
        str(step.python.with_name(f"cmake{step.python.suffix}")),
        f"-DBOARD={BOARD}",
        f"-DWEST_PYTHON={step.python}",
        "-S",
        str(build_dir / "app"),
        "-B",
        str(build_dir),
        "-DMODULES=dts",
        "-P",
        str(step.workspace / "zephyr" / "cmake" / "package_helper.cmake"),
    ]
    assert (build_dir / "app" / "prj.conf").read_text() == ""
    assert kwargs["cwd"] == step.workspace
    assert kwargs["env"]["ZEPHYR_SDK_INSTALL_DIR"] == str(SDK)
    assert kwargs["env"]["ZEPHYR_TOOLCHAIN_VARIANT"] == "zephyr"
    assert kwargs["env"]["ZEPHYR_BASE"] == str(step.workspace / "zephyr")
    assert step.installed == [(step.workspace, TOOLCHAIN)]
    # Before unpickling: edt.pickle's classes come from the workspace's edtlib
    assert step.edtlib_bases == [step.workspace / "zephyr"]


def test_get_edt_is_read_once_per_board(step: _Step) -> None:
    first = _get_edt(BOARD)
    assert _get_edt(BOARD) is first
    _get_edt("nucleo_c562re")
    assert [cmd[1] for cmd, _ in step.calls] == [
        f"-DBOARD={BOARD}",
        "-DBOARD=nucleo_c562re",
    ]


@pytest.mark.parametrize(
    ("stderr", "logged"),
    [
        (NOTICE + "unit address\n", "Zephyr's devicetree step: unit address"),
        (NOTICE, None),
    ],
)
def test_get_edt_logs_zephyrs_warnings_at_debug(
    step: _Step, caplog: pytest.LogCaptureFixture, stderr: str, logged: str | None
) -> None:
    """Zephyr's warnings, without its loading notice; nothing when only the notice."""
    step.result = subprocess.CompletedProcess([], 0, stdout="", stderr=stderr)
    with caplog.at_level(logging.DEBUG, logger=dts_lookup.__name__):
        _get_edt(BOARD)
    messages = [r.getMessage() for r in caplog.records if r.name == dts_lookup.__name__]
    assert messages == ([logged] if logged else [])


def _timeout(step: _Step) -> None:
    step.raises = subprocess.TimeoutExpired("cmake", 120)


def _no_cmake(step: _Step) -> None:
    step.raises = FileNotFoundError("no cmake")


def _cmake_error(step: _Step) -> None:
    step.result = subprocess.CompletedProcess(
        [], 1, stdout="", stderr=NOTICE + "CMake Error: Invalid BOARD\n"
    )


def _silent_failure(step: _Step) -> None:
    step.edt = None
    step.result = subprocess.CompletedProcess([], 2, stdout="", stderr=NOTICE)


def _stdout_only_failure(step: _Step) -> None:
    """The end of stdout when stderr has only the notice."""
    stdout = "".join(f"line {i}\n" for i in range(1, 13))
    step.edt = None
    step.result = subprocess.CompletedProcess([], 1, stdout=stdout, stderr=NOTICE)


def _no_pickle(step: _Step) -> None:
    step.edt = None


def _broken_pickle(step: _Step) -> None:
    step.edt = b"not a pickle"


def _stale_pickle(step: _Step) -> None:
    """A run that writes no pickle leaves an earlier run's."""
    out = CORE.relative_build_path(".zephyr_dts") / "zephyr"
    out.mkdir(parents=True)
    (out / "edt.pickle").write_bytes(pickle.dumps({"nodes": "earlier board"}))
    step.edt = None


@pytest.mark.parametrize(
    ("setup", "message"),
    [
        (_timeout, "Zephyr's devicetree step timed out"),
        (_no_cmake, "can't run CMake: no cmake"),
        (_cmake_error, "CMake Error: Invalid BOARD"),
        (_silent_failure, "CMake exit code 2"),
        (_stdout_only_failure, "line 3\nline 4\n(.|\n)*line 12$"),
        (_no_pickle, "can't read .*edt.pickle: "),
        (_broken_pickle, "can't read .*edt.pickle: "),
        (_stale_pickle, "can't read .*edt.pickle: "),
    ],
)
def test_get_edt_failures(
    step: _Step, setup: Callable[[_Step], None], message: str
) -> None:
    setup(step)
    with pytest.raises(
        EsphomeError, match=f"Can't read the devicetree of board '{BOARD}': {message}"
    ):
        _get_edt(BOARD)
    assert BOARD not in CORE.data[KEY_ZEPHYR][KEY_BOARD_EDT_CACHE]


def test_get_edt_without_a_variant() -> None:
    CORE.data[KEY_ZEPHYR] = {}
    with pytest.raises(EsphomeError, match="This build has no Zephyr variant"):
        _get_edt(BOARD)


# ---------------------------------------------------------------------------
# _load_edtlib
# ---------------------------------------------------------------------------


def _edtlib_src(base: Path) -> Path:
    src = base / "scripts" / "dts" / "python-devicetree" / "src"
    src.mkdir(parents=True)
    return src


def test_load_edtlib_imports_the_workspace_copy(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    src = _edtlib_src(tmp_path)
    (src / "devicetree").mkdir()
    (src / "devicetree" / "__init__.py").write_text("")
    (src / "devicetree" / "edtlib.py").write_text(f"WHERE = {str(src)!r}\n")
    # Copies, so another workspace's loaded copy is dropped and the test leaves none
    monkeypatch.setattr(
        sys, "modules", {**sys.modules, "devicetree": ModuleType("devicetree")}
    )
    monkeypatch.setattr(sys, "path", list(sys.path))

    assert str(src) == _load_edtlib(tmp_path).WHERE
    assert str(src.resolve()) not in sys.path


def test_load_edtlib_with_a_broken_copy(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    _edtlib_src(tmp_path)
    monkeypatch.setattr(sys, "path", list(sys.path))
    monkeypatch.setattr(sys, "modules", dict(sys.modules))
    with pytest.raises(_DtsReadError, match="can't load edtlib from .*: "):
        _load_edtlib(tmp_path)


def test_load_edtlib_without_the_workspace_copy(tmp_path: Path) -> None:
    with pytest.raises(_DtsReadError, match="has no devicetree library"):
        _load_edtlib(tmp_path)


class _FakeNode:
    def __init__(
        self,
        labels: list[str],
        buses: list[str] | None = None,
        status: str = "okay",
    ) -> None:
        self.labels = labels
        self.buses = buses or []
        self.status = status


class _FakeEdt:
    def __init__(self, nodes: list[_FakeNode], console: _FakeNode | None) -> None:
        self.nodes = nodes
        self._console = console

    def chosen_node(self, name: str) -> _FakeNode | None:
        return self._console if name == "zephyr,console" else None


def _uart(label: str, status: str = "okay") -> _FakeNode:
    return _FakeNode([label], ["uart"], status)


@pytest.fixture
def board_edt(monkeypatch: pytest.MonkeyPatch) -> Callable[..., None]:
    """Give every board the devicetree passed in, with ``console`` as zephyr,console."""

    def _set(nodes: list[_FakeNode], console: _FakeNode | None = None) -> None:
        edt = _FakeEdt(nodes, console)
        monkeypatch.setattr(dts_lookup, "_get_edt", lambda board: edt)

    return _set


def test_uart_controller_labels_enabled_first(board_edt: Callable[..., None]) -> None:
    board_edt(
        [
            _uart("usart3", "disabled"),
            _uart("usart10"),
            _uart("usart2"),
            _uart("lpuart1"),
            _uart("usart10", "disabled"),
            _uart("usart1", "disabled"),
            # Not a UART, and a UART node without a label
            _FakeNode(["i2c1"], ["i2c"]),
            _FakeNode([], ["uart"]),
        ]
    )
    # Numbers compare as numbers: usart2 before usart10
    assert get_uart_controller_labels("nucleo_c5a3zg") == [
        "lpuart1",
        "usart2",
        "usart10",
        "usart1",
        "usart3",
    ]


@pytest.mark.parametrize(
    ("console", "expected"),
    [(_uart("usart2"), "usart2"), (_FakeNode([]), None), (None, None)],
)
def test_console_uart_label(
    board_edt: Callable[..., None], console: _FakeNode | None, expected: str | None
) -> None:
    board_edt([], console)
    assert get_console_uart_label("nucleo_c5a3zg") == expected


@pytest.mark.parametrize(
    ("hw_uart", "label"),
    [("UART0", "usart2"), ("UART1", "lpuart1"), ("UART2", "usart1")],
)
def test_resolve_uart_node_label_counts_from_the_console(
    board_edt: Callable[..., None], hw_uart: str, label: str
) -> None:
    """UART0 is the console whatever its name; the others follow, enabled first."""
    console = _uart("usart2")
    board_edt([_uart("usart1", "disabled"), console, _uart("lpuart1")], console)
    assert resolve_uart_node_label("nucleo_c5a3zg", hw_uart) == label


def test_resolve_uart_node_label_rejects_a_missing_uart(
    board_edt: Callable[..., None],
) -> None:
    console = _uart("usart2")
    board_edt([console, _uart("lpuart1")], console)
    with pytest.raises(
        EsphomeError, match=r"no 'UART2': .*\(usart2\), .* 1 other UART\(s\): lpuart1"
    ):
        resolve_uart_node_label("nucleo_c5a3zg", "UART2")


def test_resolve_uart_node_label_on_a_board_with_only_the_console(
    board_edt: Callable[..., None],
) -> None:
    console = _uart("usart2")
    board_edt([console], console)
    with pytest.raises(EsphomeError, match=r"0 other UART\(s\): none"):
        resolve_uart_node_label("nucleo_c5a3zg", "UART1")


@pytest.mark.parametrize("console", [None, _FakeNode([])])
def test_resolve_uart_node_label_needs_the_console(
    board_edt: Callable[..., None], console: _FakeNode | None
) -> None:
    board_edt([_uart("usart1")], console)
    with pytest.raises(EsphomeError, match="Cannot determine the console UART"):
        resolve_uart_node_label("nucleo_c5a3zg", "UART0")
