"""Tests for preprocessing a board's devicetree as Zephyr does."""

import locale
from pathlib import Path
import re
import shutil
import subprocess
from typing import Any

import pytest

from esphome.components.zephyr import dts_lookup, framework
from esphome.components.zephyr.const import KEY_CPP_PATH, KEY_DTS_ROOTS, KEY_ZEPHYR
from esphome.components.zephyr.dts_lookup import (
    _arch_names,
    _cpp_candidate_problem,
    _cpp_command,
    _DtsReadError,
    _find_cpp,
    _get_dts_include_paths,
    _module_dts_roots,
    _preprocess_dts_file,
)
from esphome.core import CORE


@pytest.fixture(autouse=True)
def zephyr_data() -> None:
    """The caches as set_variant_core_data leaves them."""
    CORE.data[KEY_ZEPHYR] = {KEY_CPP_PATH: "", KEY_DTS_ROOTS: {}}


# gcc's output for a missing header: the error first, "compilation terminated." last
_GCC_FATAL = (
    "In file included from <command-line>:\n"
    "b.dts:1:10: fatal error: nope.h: No such file or directory\n"
    "    1 | #include <nope.h>\n"
    "      |          ^~~~~~~~\n"
    "compilation terminated.\n"
)


def _completed(
    stdout: str | bytes = "", returncode: int = 0, stderr: str | bytes = ""
) -> subprocess.CompletedProcess:
    """Text for the candidate check; the tests of _run pass every field as bytes."""
    return subprocess.CompletedProcess([], returncode, stdout=stdout, stderr=stderr)


def test_cpp_command_is_zephyrs() -> None:
    """As zephyr_dt_preprocess(): folders as -isystem, sources as -include."""
    dts, overlay, empty = Path("/x.dts"), Path("/y.overlay"), Path("/e.c")
    assert _cpp_command("cpp", ["/a", "/b"], [dts, overlay], empty) == [
        "cpp",
        "-x",
        "assembler-with-cpp",
        "-nostdinc",
        "-isystem",
        "/a",
        "-isystem",
        "/b",
        "-include",
        str(dts),
        "-include",
        str(overlay),
        "-undef",
        "-D__DTS__",
        "-E",
        str(empty),
    ]


# ---------------------------------------------------------------------------
# _find_cpp and _cpp_candidate_problem
# ---------------------------------------------------------------------------


def _fake_candidates(
    monkeypatch: pytest.MonkeyPatch, on_path: set[str], working: set[str]
) -> list[str]:
    """Candidates on PATH; the ones not `working` fail with "broken"."""
    checked: list[str] = []
    monkeypatch.setattr(
        shutil, "which", lambda name: f"/bin/{name}" if name in on_path else None
    )

    def problem(path: str) -> str | None:
        checked.append(path)
        return None if Path(path).name in working else "broken"

    monkeypatch.setattr(dts_lookup, "_cpp_candidate_problem", problem)
    return checked


@pytest.mark.parametrize(
    ("on_path", "working", "found"),
    [
        ({"cpp", "gcc", "cc"}, {"cpp", "gcc", "cc"}, "/bin/cpp"),
        # macOS: cpp is a clang alias that fails the command
        ({"cpp", "gcc", "cc"}, {"gcc", "cc"}, "/bin/gcc"),
        ({"cc"}, {"cc"}, "/bin/cc"),
    ],
)
def test_find_cpp(
    monkeypatch: pytest.MonkeyPatch, on_path: set[str], working: set[str], found: str
) -> None:
    checked = _fake_candidates(monkeypatch, on_path, working)
    assert _find_cpp() == found
    # Found once per build
    assert _find_cpp() == found
    assert len(checked) == len(set(checked))


@pytest.mark.parametrize(
    ("on_path", "message"),
    [
        (
            {"cpp", "cc"},
            (
                "No working C preprocessor (cpp, gcc or cc) found in PATH; "
                "/bin/cpp: broken; /bin/cc: broken"
            ),
        ),
        (set(), "No working C preprocessor (cpp, gcc or cc) found in PATH"),
    ],
)
def test_find_cpp_none_works(
    monkeypatch: pytest.MonkeyPatch, on_path: set[str], message: str
) -> None:
    _fake_candidates(monkeypatch, on_path, set())
    with pytest.raises(_DtsReadError, match=f"^{re.escape(message)}$"):
        _find_cpp()
    assert CORE.data[KEY_ZEPHYR][KEY_CPP_PATH] == ""


@pytest.mark.parametrize(
    ("result", "problem"),
    [
        (_completed(), None),
        (_completed(returncode=1, stderr="clang: error: bad\n"), "clang: error: bad"),
        (_completed(returncode=1), "exit code 1"),
        (FileNotFoundError("gone"), "gone"),
        (subprocess.TimeoutExpired("cpp", 10), "timed out"),
    ],
)
def test_cpp_candidate_problem(
    monkeypatch: pytest.MonkeyPatch, result: Any, problem: str | None
) -> None:
    def run(cmd: list[str], **kwargs: Any) -> subprocess.CompletedProcess:
        # The check runs the real command on an empty file
        assert cmd[:4] == ["/bin/cpp", "-x", "assembler-with-cpp", "-nostdinc"]
        assert Path(cmd[-1]).name == "empty_file.c"
        # Output that isn't valid text still gives a reason
        assert kwargs["errors"] == "replace"
        if isinstance(result, Exception):
            raise result
        return result

    monkeypatch.setattr(subprocess, "run", run)
    assert _cpp_candidate_problem("/bin/cpp") == problem


# ---------------------------------------------------------------------------
# _preprocess_dts_file
# ---------------------------------------------------------------------------


def test_preprocess_dts_file_runs_one_pass_over_every_source(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """An overlay may use a macro that only the base tree's own #include defines."""
    try:
        _find_cpp()
    except _DtsReadError as err:
        pytest.skip(str(err))
    zephyr_base = tmp_path / "zephyr"
    (zephyr_base / "misc").mkdir(parents=True)
    (zephyr_base / "misc" / "empty_file.c").write_text("")
    (zephyr_base / "include").mkdir()
    (zephyr_base / "include" / "values.h").write_text("#define MY_VALUE 42\n")
    board_dir = tmp_path / "board"
    board_dir.mkdir()
    (board_dir / "my_board.dts").write_text(
        "#include <values.h>\n/ { prop = <1>; };\n#ifdef linux\nhost = <1>;\n#endif\n"
    )
    (board_dir / "my_board_1.overlay").write_text("/ { value = <MY_VALUE>; };\n")
    monkeypatch.setattr(
        dts_lookup, "_get_dts_include_paths", lambda *_: [str(zephyr_base / "include")]
    )

    out = _preprocess_dts_file(
        [board_dir / "my_board.dts", board_dir / "my_board_1.overlay"],
        zephyr_base,
        board_dir,
    )
    assert "value = <42>;" in out
    assert "prop = <1>;" in out
    # -undef: no host macros
    assert "host" not in out


def _fake_run(monkeypatch: pytest.MonkeyPatch, result: Any) -> None:
    def run(*args: Any, **kwargs: Any) -> subprocess.CompletedProcess:
        if isinstance(result, Exception):
            raise result
        return result

    monkeypatch.setattr(subprocess, "run", run)


@pytest.fixture
def fake_cpp(monkeypatch: pytest.MonkeyPatch) -> None:
    """A preprocessor already found, with no include folders."""
    CORE.data[KEY_ZEPHYR][KEY_CPP_PATH] = "/bin/cpp"
    monkeypatch.setattr(dts_lookup, "_get_dts_include_paths", lambda *_: [])


@pytest.mark.usefixtures("fake_cpp")
def test_preprocess_dts_file_reads_utf8_text(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """As dtlib reads the file, whatever the host's locale, with text mode's newlines."""
    _fake_run(monkeypatch, _completed('a = "µ";\r\nb;\rc;\n'.encode(), 0, b""))
    out = _preprocess_dts_file([tmp_path / "b.dts"], tmp_path, tmp_path)
    assert out == 'a = "µ";\nb;\nc;\n'


@pytest.mark.usefixtures("fake_cpp")
@pytest.mark.parametrize(
    ("result", "message"),
    [
        (
            _completed(b"", 1, _GCC_FATAL.encode()),
            "cpp failed: " + _GCC_FATAL.strip(),
        ),
        (_completed(b"", 1, b""), "cpp failed: exit code 1"),
        (subprocess.TimeoutExpired("cpp", 30), "cpp timed out"),
        (FileNotFoundError("gone"), "cpp failed: gone"),
        (
            _completed(b"\xff", 0, b""),
            (
                "cpp output isn't UTF-8: 'utf-8' codec can't decode byte 0xff in "
                "position 0: invalid start byte"
            ),
        ),
    ],
)
def test_preprocess_dts_file_failures(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, result: Any, message: str
) -> None:
    _fake_run(monkeypatch, result)
    with pytest.raises(_DtsReadError, match=f"^{re.escape(message)}$"):
        _preprocess_dts_file([tmp_path / "b.dts"], tmp_path, tmp_path)


@pytest.mark.usefixtures("fake_cpp")
@pytest.mark.parametrize(
    ("encoding", "message"),
    [
        ("latin-1", "cpp failed: bad ÿ byte"),
        # A byte the host's encoding can't read doesn't hide the failure
        ("ascii", "cpp failed: bad � byte"),
    ],
)
def test_preprocess_dts_file_failure_in_the_hosts_encoding(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, encoding: str, message: str
) -> None:
    monkeypatch.setattr(locale, "getpreferredencoding", lambda _: encoding)
    _fake_run(monkeypatch, _completed(b"", 1, b"bad \xff byte\n"))
    with pytest.raises(_DtsReadError, match=f"^{re.escape(message)}$"):
        _preprocess_dts_file([tmp_path / "b.dts"], tmp_path, tmp_path)


# ---------------------------------------------------------------------------
# _module_dts_roots and _arch_names
# ---------------------------------------------------------------------------


def _fake_zephyr_module(
    monkeypatch: pytest.MonkeyPatch, settings: str | None, calls: list[dict[str, Any]]
) -> None:
    """zephyr_module.py writing `settings` to its --settings-out file."""

    def run(cmd: list[str], **kwargs: Any) -> subprocess.CompletedProcess:
        calls.append({"cmd": cmd, **kwargs})
        if settings is not None:
            Path(cmd[cmd.index("--settings-out") + 1]).write_text(
                settings, encoding="utf-8"
            )
        return _completed(b"", 0, b"")

    monkeypatch.setattr(subprocess, "run", run)


def test_module_dts_roots(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(framework, "get_zephyr_tools_path", lambda: tmp_path / "t")
    zephyr_base = tmp_path / "zephyr-v4.5.0" / "zephyr"
    calls: list[dict[str, Any]] = []
    _fake_zephyr_module(
        monkeypatch,
        "# comment\n"
        '"DTS_ROOT":"/ws/modules/hal/nxp"\n'
        '"SOC_ROOT":"/ws/modules/hal/nxp"\n'
        '"DTS_ROOT":"/ws/modules/hal/stm32"\n',
        calls,
    )
    assert _module_dts_roots(zephyr_base) == [
        Path("/ws/modules/hal/nxp"),
        Path("/ws/modules/hal/stm32"),
    ]
    # In the workspace's venv, from zephyr/, as Zephyr's build runs it
    assert len(calls) == 1
    call = calls[0]
    assert call["cmd"][0].startswith(str(tmp_path / "t" / "penvs" / "zephyr-v4.5.0"))
    assert call["cmd"][1:4] == [
        str(zephyr_base / "scripts" / "zephyr_module.py"),
        "--zephyr-base",
        str(zephyr_base),
    ]
    assert call["cwd"] == zephyr_base


@pytest.mark.parametrize(
    ("result", "message"),
    [
        (
            _completed(b"", 1, b"x\nERROR: bad module\n"),
            "zephyr_module.py failed: x\nERROR: bad module",
        ),
        (_completed(b"", 1, b""), "zephyr_module.py failed: exit code 1"),
        (subprocess.TimeoutExpired("py", 60), "zephyr_module.py timed out"),
        (FileNotFoundError("no python"), "zephyr_module.py failed: no python"),
        # It finished but wrote no settings
        (None, "zephyr_module.py wrote no settings: .*No such file"),
    ],
)
def test_module_dts_roots_failures(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, result: Any, message: str
) -> None:
    if result is None:
        _fake_zephyr_module(monkeypatch, None, [])
    else:
        _fake_run(monkeypatch, result)
    with pytest.raises(_DtsReadError, match=message):
        _module_dts_roots(tmp_path / "zephyr")


def test_arch_names_reversed(tmp_path: Path) -> None:
    (tmp_path / "arch").mkdir()
    (tmp_path / "arch" / "archs.yml").write_text(
        "archs:\n  - name: arc\n    path: arc\n  - name: arm\n  - name: arm64\n"
    )
    assert _arch_names(tmp_path) == ["arm64", "arm", "arc"]


@pytest.mark.parametrize("content", [None, "archs: [\n", "other: 1\n", "archs: [1]\n"])
def test_arch_names_unreadable(tmp_path: Path, content: str | None) -> None:
    if content is not None:
        (tmp_path / "arch").mkdir()
        (tmp_path / "arch" / "archs.yml").write_text(content)
    with pytest.raises(_DtsReadError, match="can't read the architectures"):
        _arch_names(tmp_path)


# ---------------------------------------------------------------------------
# _get_dts_include_paths
# ---------------------------------------------------------------------------


def _dirs(root: Path, *subdirs: str) -> Path:
    for sub in subdirs:
        (root / sub).mkdir(parents=True, exist_ok=True)
    return root


def test_get_dts_include_paths_in_zephyrs_order(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    zephyr_base = _dirs(
        tmp_path / "zephyr",
        "include/zephyr",
        "dts/common",
        "dts/vendor",
        "dts/arm",
        "dts/arm64",
        # Not an architecture, so not searched
        "dts/ti",
        "dts/bindings",
    )
    (zephyr_base / "arch").mkdir()
    (zephyr_base / "arch" / "archs.yml").write_text(
        "archs:\n  - name: arm\n  - name: arm64\n  - name: riscv\n"
    )
    hal = _dirs(tmp_path / "modules" / "hal" / "vendor", "dts", "include")
    board_dir = _dirs(tmp_path / "boards" / "my_board", "dts")
    calls: list[Path] = []

    def module_roots(base: Path) -> list[Path]:
        calls.append(base)
        # A root named twice, by two paths, counts once
        return [hal, hal / ".." / hal.name]

    monkeypatch.setattr(dts_lookup, "_module_dts_roots", module_roots)
    expected = [
        str(hal / "include"),
        str(hal / "dts"),
        str(board_dir / "dts"),
        *(
            str(zephyr_base / sub)
            for sub in (
                "include",
                "include/zephyr",
                "dts/common",
                "dts/vendor",
                "dts/arm64",
                "dts/arm",
                "dts",
            )
        ),
    ]
    assert _get_dts_include_paths(zephyr_base, board_dir) == expected
    # The roots are found once per board folder and build
    assert _get_dts_include_paths(zephyr_base, board_dir) == expected
    assert calls == [zephyr_base]
    assert CORE.data[KEY_ZEPHYR][KEY_DTS_ROOTS] == {
        str(board_dir): [hal, board_dir, zephyr_base]
    }


def test_get_dts_include_paths_per_board_folder(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    zephyr_base = _dirs(tmp_path / "zephyr", "dts")
    (zephyr_base / "arch").mkdir()
    (zephyr_base / "arch" / "archs.yml").write_text("archs: []\n")
    monkeypatch.setattr(dts_lookup, "_module_dts_roots", lambda _: [])
    one = _dirs(tmp_path / "one", "include")
    two = tmp_path / "two"
    assert _get_dts_include_paths(zephyr_base, one) == [
        str(one / "include"),
        str(zephyr_base / "dts"),
    ]
    assert _get_dts_include_paths(zephyr_base, two) == [str(zephyr_base / "dts")]
