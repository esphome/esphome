"""Tests for the ninja build-tool helper script."""

from __future__ import annotations

import contextlib
from pathlib import Path
import subprocess
import sys
from unittest.mock import MagicMock, patch

import pytest

from esphome.build_gen import build_tool


def test_ar_removes_stale_archive(tmp_path: Path) -> None:
    archive = tmp_path / "lib.a"
    archive.write_text("stale")
    rsp = tmp_path / "lib.a.rsp"
    rsp.write_text("a.o\n")
    with (
        patch.object(
            build_tool.sys,
            "argv",
            ["build_tool", "ar", "ar-bin", str(archive), str(rsp)],
        ),
        patch.object(
            build_tool.subprocess, "run", return_value=MagicMock(returncode=0)
        ) as mock_run,
    ):
        assert build_tool.main() == 0
    assert not archive.exists()
    # The rspfile is expanded by the shim (GNU ar would escape backslashes)
    assert mock_run.call_args[0][0] == ["ar-bin", "rcs", str(archive), "a.o"]


def test_copy(tmp_path: Path) -> None:
    src = tmp_path / "firmware.bin"
    src.write_text("data")
    dst = tmp_path / "firmware.factory.bin"
    with patch.object(
        build_tool.sys, "argv", ["build_tool", "copy", str(src), str(dst)]
    ):
        assert build_tool.main() == 0
    assert dst.read_text() == "data"


def test_unknown_mode(capsys: pytest.CaptureFixture[str]) -> None:
    with patch.object(build_tool.sys, "argv", ["build_tool", "bogus"]):
        assert build_tool.main() == 1
    assert "unknown build_tool mode" in capsys.readouterr().err


def test_runs_as_script(tmp_path: Path) -> None:
    """The ninja rules invoke the file as a plain script."""

    src = tmp_path / "a.bin"
    src.write_text("x")
    dst = tmp_path / "b.bin"
    result = subprocess.run(
        [sys.executable, build_tool.__file__, "copy", str(src), str(dst)],
        check=False,
    )
    assert result.returncode == 0
    assert dst.read_text() == "x"


def test_ar_expands_rspfile_without_escaping(tmp_path) -> None:
    """Backslash paths survive: the shim expands the rspfile itself instead
    of letting GNU ar treat backslashes as escapes."""
    rsp = tmp_path / "objs.rsp"
    rsp.write_text("obj/a.o\nsub\\b.o\n")
    with (
        patch.object(
            build_tool.sys,
            "argv",
            ["build_tool", "ar", "ar-bin", str(tmp_path / "lib.a"), str(rsp)],
        ),
        patch.object(
            build_tool.subprocess, "run", return_value=MagicMock(returncode=0)
        ) as mock_run,
    ):
        assert build_tool.main() == 0
    assert mock_run.call_args[0][0] == [
        "ar-bin",
        "rcs",
        str(tmp_path / "lib.a"),
        "obj/a.o",
        "sub\\b.o",
    ]


def test_ar_unquotes_ninja_escaped_paths(tmp_path: Path) -> None:
    """The shim strips a simple surrounding quote, since ninja shell-
    quotes special rsp paths, so ar sees the real filename."""
    rsp = tmp_path / "t.rsp"
    rsp.write_text("'obj/a b.o'\nobj/c.o\n")
    with (
        patch.object(
            build_tool.sys, "argv", ["bt", "ar", "/usr/bin/ar", "lib.a", str(rsp)]
        ),
        patch.object(build_tool.subprocess, "run") as mock_run,
    ):
        mock_run.return_value.returncode = 0
        rc = build_tool.main()
    assert rc == 0
    assert mock_run.call_args.args[0] == [
        "/usr/bin/ar",
        "rcs",
        "lib.a",
        "obj/a b.o",
        "obj/c.o",
    ]


def test_ar_empty_object_list_fails(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """A lost object list is an error here, not undefined symbols at link."""
    rsp = tmp_path / "t.rsp"
    rsp.write_text("\n\n")
    with patch.object(
        build_tool.sys, "argv", ["bt", "ar", "/usr/bin/ar", "lib.a", str(rsp)]
    ):
        rc = build_tool.main()
    assert rc == 1
    assert "no objects listed" in capsys.readouterr().err


def test_ar_batches_long_object_lists(tmp_path: Path) -> None:
    """The expanded argv must stay under the Windows 32767-char limit: a
    long object list creates with rcs, then appends with qs."""
    archive = tmp_path / "lib.a"
    rsp = tmp_path / "lib.a.rsp"
    objects = [f"dir/{'x' * 120}_{i}.o" for i in range(400)]
    rsp.write_text("\n".join(objects) + "\n")
    with (
        patch.object(
            build_tool.sys,
            "argv",
            ["build_tool", "ar", "ar-bin", str(archive), str(rsp)],
        ),
        patch.object(
            build_tool.subprocess, "run", return_value=MagicMock(returncode=0)
        ) as mock_run,
    ):
        assert build_tool.main() == 0
    calls = [c[0][0] for c in mock_run.call_args_list]
    assert len(calls) > 1
    assert calls[0][1] == "rcs"
    assert all(c[1] == "qs" for c in calls[1:])
    assert [o for c in calls for o in c[3:]] == objects
    assert all(sum(len(a) + 1 for a in c) < 32000 for c in calls)


def test_ar_batch_failure_stops(tmp_path: Path) -> None:
    """A failing batch propagates its exit code without running the rest."""
    archive = tmp_path / "lib.a"
    rsp = tmp_path / "lib.a.rsp"
    rsp.write_text("\n".join(f"{'y' * 200}_{i}.o" for i in range(300)) + "\n")
    with (
        patch.object(
            build_tool.sys,
            "argv",
            ["build_tool", "ar", "ar-bin", str(archive), str(rsp)],
        ),
        patch.object(
            build_tool.subprocess,
            "run",
            side_effect=lambda cmd, **kw: (
                archive.write_text("partial"),
                MagicMock(returncode=3),
            )[1],
        ) as mock_run,
    ):
        assert build_tool.main() == 3
    assert mock_run.call_count == 1
    # The failed batch must not leave a truncated archive behind
    assert not archive.exists()


def test_ar_exception_leaves_no_partial_archive(tmp_path: Path) -> None:
    """A missing ar binary mid-loop must not leave a truncated archive from
    earlier successful batches."""
    archive = tmp_path / "lib.a"
    rsp = tmp_path / "lib.a.rsp"
    rsp.write_text("a.o\n")
    with (
        patch.object(
            build_tool.sys,
            "argv",
            ["build_tool", "ar", "ar-bin", str(archive), str(rsp)],
        ),
        patch.object(
            build_tool.subprocess,
            "run",
            side_effect=lambda cmd, **kw: (
                archive.write_text("partial"),
                (_ for _ in ()).throw(FileNotFoundError("no ar")),
            ),
        ),
        pytest.raises(FileNotFoundError),
    ):
        build_tool.main()
    assert not archive.exists()


def test_surplus_arguments_error(capsys: pytest.CaptureFixture[str]) -> None:
    """A mis-specified ninja rule passing extra operands errors instead of
    silently dropping them."""
    with patch.object(
        build_tool.sys, "argv", ["build_tool", "copy", "a", "b", "extra"]
    ):
        assert build_tool.main() == 1
    assert "expected 2 arguments, got 3" in capsys.readouterr().err


def test_copy_same_file_keeps_the_input(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """A same-file copy (dst IS src) must not unlink the input, and fails
    with a message and exit code like the other shim paths."""
    src = tmp_path / "firmware.bin"
    src.write_bytes(b"image")
    with patch.object(
        build_tool.sys, "argv", ["build_tool", "copy", str(src), str(src)]
    ):
        assert build_tool.main() == 1
    assert src.read_bytes() == b"image"
    assert "failed" in capsys.readouterr().err


def test_copy_failure_leaves_no_partial_output(tmp_path: Path) -> None:
    """A failed copy unlinks the destination; a partial firmware image must
    never be left on disk."""
    dst = tmp_path / "firmware.factory.bin"
    dst.write_text("stale")
    with (
        patch.object(build_tool.shutil, "copyfile", side_effect=OSError("disk full")),
        patch.object(
            build_tool.sys,
            "argv",
            ["build_tool", "copy", str(tmp_path / "src.bin"), str(dst)],
        ),
    ):
        assert build_tool.main() == 1
    assert not dst.exists()


_USAGE = """Memory region         Used Size  Region Size  %age Used
     iram1_0_seg:       30000 B        32 KB     91.55%
     dram0_0_seg:       40000 B        80 KB     48.83%
"""
_OVERFLOW = "ld: region `iram1_0_seg' overflowed by 200 bytes\n"
_NO_FIT = "ld: firmware.elf section `.text1' will not fit in region `iram1_0_seg'\n"
_DISCARDED = """\
Discarded input sections

 .iram.word_data
                0x00000000      0x100 src/unused.cpp.o
"""
_MAP = (
    _DISCARDED
    + """
Linker script and memory map

 .iram.word_data
                0x40107e00      0x200 src/esphome/components/esp8266/preferences.cpp.o
"""
)
_LINK_CMD = ["g++", "-o", "firmware.elf", "a.o"]


def _run_link(
    tmp_path: Path,
    results: list[tuple[int, str]],
    map_text: str = _MAP,
    scripts: tuple[str, ...] = ("iram", "dram"),
) -> tuple[int, MagicMock]:
    map_file = tmp_path / "firmware.map"
    map_file.write_text(map_text)
    # The link runs in the build dir, next to the patched scripts
    for kind in scripts:
        (tmp_path / "ld" / f"word_{kind}").mkdir(parents=True)
        (tmp_path / "ld" / f"word_{kind}" / build_tool._WORD_DATA_SCRIPT).write_text("")
    procs = [MagicMock(returncode=rc, stdout=out, stderr="") for rc, out in results]
    with (
        patch.object(
            build_tool.sys,
            "argv",
            ["build_tool", "link_word_data", str(map_file), "--", *_LINK_CMD],
        ),
        patch.object(build_tool.subprocess, "run", side_effect=procs) as mock_run,
        contextlib.chdir(tmp_path),
    ):
        rc = build_tool.main()
    return rc, mock_run


def test_link_word_data_fits_in_iram(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    rc, mock_run = _run_link(tmp_path, [(0, _USAGE)])
    assert rc == 0
    assert mock_run.call_args[0][0][:3] == [
        "g++",
        "-Lld/word_iram",
        "-Wl,--print-memory-usage",
    ]
    out = capsys.readouterr().out
    assert "moved 512 B to IRAM (30000 B used)" in out
    assert "Memory region" not in out


@pytest.mark.parametrize("error", [_OVERFLOW, _NO_FIT])
def test_link_word_data_overflow_relinks_in_dram(
    tmp_path: Path, capsys: pytest.CaptureFixture[str], error: str
) -> None:
    map_text = _MAP.replace("0x40107e00", "0x3fff0000")
    rc, mock_run = _run_link(tmp_path, [(1, error + _USAGE), (0, _USAGE)], map_text)
    assert rc == 0
    assert [c[0][0][1] for c in mock_run.call_args_list] == [
        "-Lld/word_iram",
        "-Lld/word_dram",
    ]
    out = capsys.readouterr().out
    assert "kept 512 B in DRAM: IRAM overflowed (30000 B used)\n" in out
    # The failed IRAM link's errors are not shown
    assert "iram1_0_seg'" not in out


def test_link_word_data_other_failure_does_not_relink(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    rc, mock_run = _run_link(tmp_path, [(1, "undefined reference to `foo'")])
    assert rc == 1
    assert mock_run.call_count == 1
    assert "undefined reference" in capsys.readouterr().out


def test_link_word_data_no_word_data_is_quiet(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    rc, _ = _run_link(tmp_path, [(0, "warning: something\n" + _USAGE)], "")
    assert rc == 0
    assert capsys.readouterr().out == "warning: something\n"


@pytest.mark.parametrize(
    "args",
    [["map", "g++"], ["map", "x", "g++"], ["map", "--"]],
)
def test_link_word_data_bad_arguments(
    args: list[str], capsys: pytest.CaptureFixture[str]
) -> None:
    with patch.object(build_tool.sys, "argv", ["build_tool", "link_word_data", *args]):
        assert build_tool.main() == 1
    assert "link_word_data" in capsys.readouterr().err


def test_link_word_data_unreadable_map_warns(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """A link that succeeds without a readable map still succeeds, and says why there is no placement line."""
    with (
        patch.object(
            build_tool.sys,
            "argv",
            [
                "build_tool",
                "link_word_data",
                str(tmp_path / "missing.map"),
                "--",
                *_LINK_CMD,
            ],
        ),
        patch.object(
            build_tool.subprocess,
            "run",
            return_value=MagicMock(returncode=0, stdout=_USAGE, stderr=""),
        ),
        contextlib.chdir(tmp_path),
    ):
        (tmp_path / "ld" / "word_iram").mkdir(parents=True)
        (tmp_path / "ld" / "word_iram" / build_tool._WORD_DATA_SCRIPT).write_text("")
        assert build_tool.main() == 0
    out, err = capsys.readouterr()
    assert "word data" not in out
    assert "cannot read" in err and "missing.map" in err


def test_link_word_data_ignores_discarded_sections(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    rc, _ = _run_link(tmp_path, [(0, _USAGE)], _DISCARDED)
    assert rc == 0
    assert "word data" not in capsys.readouterr().out


def test_link_word_data_fails_when_the_data_lands_outside_iram(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """Placement comes from the map address: DRAM without an overflow is a wrong placement."""
    rc, mock_run = _run_link(
        tmp_path, [(0, "")], _MAP.replace("0x40107e00", "0x3fff0000")
    )
    assert rc == 1
    assert mock_run.call_count == 1
    captured = capsys.readouterr()
    assert "512 B linked outside IRAM without an overflow" in captured.err
    assert "kept" not in captured.out


@pytest.mark.parametrize("missing", ["iram", "dram"])
def test_link_word_data_needs_the_patched_script(
    tmp_path: Path, capsys: pytest.CaptureFixture[str], missing: str
) -> None:
    """A missing script dir is an error, not an orphan placement."""
    present = tuple(kind for kind in ("iram", "dram") if kind != missing)
    error = _OVERFLOW + _USAGE
    rc, mock_run = _run_link(tmp_path, [(1, error), (0, _USAGE)], scripts=present)
    assert rc == 1
    # The message formats a Path, so the separator follows the platform
    script = Path("ld", f"word_{missing}", build_tool._WORD_DATA_SCRIPT)
    assert f"{script} is missing" in capsys.readouterr().out


def test_link_word_data_relink_without_word_data_is_reported(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """An overflow that needed a relink is reported even when no word data was linked."""
    rc, mock_run = _run_link(tmp_path, [(1, _OVERFLOW), (0, _USAGE)], _DISCARDED)
    assert rc == 0
    assert mock_run.call_count == 2
    assert (
        "ESP8266 word data: relinked after an iram1_0_seg overflow (30000 B used)"
        in capsys.readouterr().out
    )


def test_link_word_data_counts_enlarged_testing_iram(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """Testing mode's enlarged iram1_0_seg places word data above the real 64 KB of IRAM."""
    rc, _ = _run_link(tmp_path, [(0, _USAGE)], _MAP.replace("0x40107e00", "0x40118000"))
    assert rc == 0
    assert "moved 512 B to IRAM" in capsys.readouterr().out
