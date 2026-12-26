"""Tests for esphome.framework_helpers."""

# pylint: disable=protected-access

import errno
import gzip
import hashlib
import importlib.util
import io
import json
import logging
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import threading
import time
from unittest.mock import MagicMock, Mock, call, patch
import zipfile

import pytest
import requests as req

from esphome import framework_helpers
from esphome.core import EsphomeError
from esphome.framework_helpers import (
    _7z_extract_all,
    _BatchDownloadProgress,
    _detect_archive_root,
    _tar_extract_all,
    _zip_extract_all,
    archive_extract_all,
    create_venv,
    download_and_extract,
    download_from_mirrors,
    download_with_resume,
    get_project_compile_flags,
    get_project_cxx_compile_flags,
    get_project_link_flags,
    get_python_env_executable_path,
    get_system_python_path,
    rename_with_retry,
    rmdir,
    run_batch_downloads,
    run_command,
    run_command_ok,
    str_to_lst_of_str,
)

_HAS_PY7ZR = importlib.util.find_spec("py7zr") is not None

# ---------------------------------------------------------------------------
# str_to_lst_of_str
# ---------------------------------------------------------------------------


@pytest.mark.parametrize(
    ("value", "expected"),
    [
        ("a;b;c", ["a", "b", "c"]),
        ("  a ; b ", ["a", "b"]),
        (";; a ;;", ["a"]),
        ("single", ["single"]),
        ("", []),
        (["already", "a", "list"], ["already", "a", "list"]),
    ],
)
def test_str_to_lst_of_str(value: str | list, expected: list) -> None:
    assert str_to_lst_of_str(value) == expected


# ---------------------------------------------------------------------------
# rmdir
# ---------------------------------------------------------------------------


def test_rmdir_nonexistent_is_noop(tmp_path: Path) -> None:
    rmdir(tmp_path / "missing")


def test_rmdir_removes_existing_directory(tmp_path: Path) -> None:
    d = tmp_path / "to_remove"
    d.mkdir()
    (d / "file.txt").write_text("x")
    rmdir(d)
    assert not d.exists()


def test_rmdir_logs_debug_with_msg(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    d = tmp_path / "logged"
    d.mkdir()
    with caplog.at_level(logging.DEBUG, logger="esphome.framework_helpers"):
        rmdir(d, msg="cleanup message")
    assert "cleanup message" in caplog.text


def test_rmdir_raises_runtime_error_on_os_error(tmp_path: Path) -> None:
    d = tmp_path / "stubborn"
    d.mkdir()
    with (
        patch("esphome.framework_helpers.rmtree", side_effect=OSError("perm denied")),
        pytest.raises(RuntimeError, match="can't remove"),
    ):
        rmdir(d, msg="cleanup step")


# ---------------------------------------------------------------------------
# get_system_python_path
# ---------------------------------------------------------------------------


def test_get_system_python_path_returns_env_var() -> None:
    with patch.dict(os.environ, {"PYTHONEXEPATH": "/custom/python"}):
        assert get_system_python_path() == "/custom/python"


def test_get_system_python_path_falls_back_to_sys_executable() -> None:
    env = {k: v for k, v in os.environ.items() if k != "PYTHONEXEPATH"}
    with patch.dict(os.environ, env, clear=True):
        assert get_system_python_path() == os.path.normpath(sys.executable)


# ---------------------------------------------------------------------------
# get_python_env_executable_path
# ---------------------------------------------------------------------------


@pytest.mark.skipif(os.name != "posix", reason="PosixPath construction requires POSIX")
def test_get_python_env_executable_path_posix() -> None:
    assert get_python_env_executable_path("/env", "python") == Path("/env/bin/python")


@pytest.mark.skipif(os.name != "nt", reason="WindowsPath construction requires Windows")
def test_get_python_env_executable_path_windows() -> None:
    assert get_python_env_executable_path("/env", "python") == Path(
        "/env/Scripts/python.exe"
    )


# ---------------------------------------------------------------------------
# run_command
# ---------------------------------------------------------------------------


def test_run_command_success_returns_stdout(mock_subprocess_run: Mock) -> None:
    mock_subprocess_run.return_value = Mock(returncode=0, stdout="out\n", stderr="")
    ok, stdout, _stderr = run_command(["echo", "hello"])
    assert ok is True
    assert stdout == "out\n"


def test_run_command_failure_returns_false(mock_subprocess_run: Mock) -> None:
    mock_subprocess_run.return_value = Mock(returncode=1, stdout="", stderr="boom")
    ok, _stdout, stderr = run_command(["bad"])
    assert ok is False
    assert stderr == "boom"


def test_run_command_stream_output_success(mock_subprocess_run: Mock) -> None:
    mock_subprocess_run.return_value = Mock(returncode=0)
    ok, stdout, stderr = run_command(["cmd"], stream_output=True)
    assert ok is True
    assert stdout is None
    assert stderr is None


def test_run_command_stream_output_failure(mock_subprocess_run: Mock) -> None:
    mock_subprocess_run.return_value = Mock(returncode=2)
    ok, stdout, _stderr = run_command(["cmd"], stream_output=True)
    assert ok is False
    assert stdout is None


def test_run_command_subprocess_error_returns_false(mock_subprocess_run: Mock) -> None:
    mock_subprocess_run.side_effect = subprocess.SubprocessError("exploded")
    ok, stdout, stderr = run_command(["cmd"])
    assert ok is False
    assert stdout is None
    assert stderr is None


def test_run_command_os_error_returns_false(mock_subprocess_run: Mock) -> None:
    mock_subprocess_run.side_effect = OSError("not found")
    ok, _stdout, _stderr = run_command(["cmd"])
    assert ok is False


def test_run_command_passes_env(mock_subprocess_run: Mock) -> None:
    mock_subprocess_run.return_value = Mock(returncode=0, stdout="", stderr="")
    run_command(["cmd"], env={"MY_VAR": "42"})
    assert mock_subprocess_run.call_args[1]["env"]["MY_VAR"] == "42"


def test_run_command_pops_inherited_pythonpath(mock_subprocess_run: Mock) -> None:
    """A PYTHONPATH from the parent environment must not leak into subprocesses."""
    mock_subprocess_run.return_value = Mock(returncode=0, stdout="", stderr="")
    with patch.dict(os.environ, {"PYTHONPATH": "/outside/site-packages"}):
        run_command(["cmd"])
    assert "PYTHONPATH" not in mock_subprocess_run.call_args[1]["env"]


def test_run_command_env_pythonpath_preferred_over_pop(
    mock_subprocess_run: Mock,
) -> None:
    """A PYTHONPATH set explicitly via ``env`` is passed through."""
    mock_subprocess_run.return_value = Mock(returncode=0, stdout="", stderr="")
    with patch.dict(os.environ, {"PYTHONPATH": "/outside/site-packages"}):
        run_command(["cmd"], env={"PYTHONPATH": "/idf/tools"})
    assert mock_subprocess_run.call_args[1]["env"]["PYTHONPATH"] == "/idf/tools"


def test_run_command_clean_env_leaves_out_the_shell(mock_subprocess_run: Mock) -> None:
    mock_subprocess_run.return_value = Mock(returncode=0, stdout="", stderr="")
    with patch.dict(os.environ, {"FROM_SHELL": "1"}):
        run_command(["cmd"], env={"MY_VAR": "42"}, clean_env=True)
    assert mock_subprocess_run.call_args[1]["env"] == {"MY_VAR": "42"}


def test_run_command_passes_cwd(mock_subprocess_run: Mock, tmp_path: Path) -> None:
    mock_subprocess_run.return_value = Mock(returncode=0, stdout="", stderr="")
    run_command(["cmd"], cwd=str(tmp_path))
    assert mock_subprocess_run.call_args[1]["cwd"] == str(tmp_path)


# ---------------------------------------------------------------------------
# run_command_ok
# ---------------------------------------------------------------------------


def test_run_command_ok_true(mock_subprocess_run: Mock) -> None:
    mock_subprocess_run.return_value = Mock(returncode=0, stdout="", stderr="")
    assert run_command_ok(["cmd"]) is True


def test_run_command_ok_false(mock_subprocess_run: Mock) -> None:
    mock_subprocess_run.return_value = Mock(returncode=1, stdout="", stderr="")
    assert run_command_ok(["cmd"]) is False


# ---------------------------------------------------------------------------
# create_venv
# ---------------------------------------------------------------------------


def test_create_venv_calls_run_command_ok(tmp_path: Path) -> None:
    with patch(
        "esphome.framework_helpers.run_command_ok", return_value=True
    ) as mock_cmd:
        create_venv(tmp_path / "env", msg="test")
    mock_cmd.assert_called_once()


def test_create_venv_raises_on_failure(tmp_path: Path) -> None:
    with (
        patch("esphome.framework_helpers.run_command_ok", return_value=False),
        pytest.raises(RuntimeError, match="Can't create Python virtual environment"),
    ):
        create_venv(tmp_path / "env", msg="test")


# ---------------------------------------------------------------------------
# _detect_archive_root
# ---------------------------------------------------------------------------


@pytest.mark.parametrize(
    ("names", "expected"),
    [
        (["wrapper/", "wrapper/a.txt", "wrapper/sub/b.txt"], "wrapper"),
        (["root1/a.txt", "root2/b.txt"], None),
        (["wrapper"], None),  # no descendant → None
        (["", "wrapper/file.txt"], "wrapper"),  # empty names skipped
        (["wrapper\\file.txt"], "wrapper"),  # backslash normalised
        (["w/a", "w/b", "w/c"], "w"),
    ],
)
def test_detect_archive_root(names: list[str], expected: str | None) -> None:
    assert _detect_archive_root(names) == expected


# ---------------------------------------------------------------------------
# Tar archive helpers
# ---------------------------------------------------------------------------


def _make_tar(
    members: list[tarfile.TarInfo],
    file_contents: dict[str, bytes] | None = None,
) -> io.BytesIO:
    buf = io.BytesIO()
    contents = file_contents or {}
    with tarfile.open(fileobj=buf, mode="w") as tf:
        for info in members:
            if info.isreg() and info.name in contents:
                data = contents[info.name]
                info.size = len(data)
                tf.addfile(info, io.BytesIO(data))
            else:
                tf.addfile(info)
    buf.seek(0)
    return buf


def _reg(name: str) -> tarfile.TarInfo:
    info = tarfile.TarInfo(name=name)
    info.type = tarfile.REGTYPE
    info.size = 0
    info.mode = 0o644
    return info


def _dir(name: str) -> tarfile.TarInfo:
    info = tarfile.TarInfo(name=name)
    info.type = tarfile.DIRTYPE
    info.mode = 0o755
    return info


def _sym(name: str, target: str) -> tarfile.TarInfo:
    info = tarfile.TarInfo(name=name)
    info.type = tarfile.SYMTYPE
    info.linkname = target
    info.mode = 0o777
    return info


def _special(name: str) -> tarfile.TarInfo:
    info = tarfile.TarInfo(name=name)
    info.type = tarfile.CHRTYPE
    info.mode = 0o600
    return info


def _hlnk(name: str, target: str) -> tarfile.TarInfo:
    info = tarfile.TarInfo(name=name)
    info.type = tarfile.LNKTYPE
    info.linkname = target
    info.mode = 0o644
    return info


# ---------------------------------------------------------------------------
# _tar_extract_all — branches not covered by the hard-link prefix-strip tests
# ---------------------------------------------------------------------------


class TestTarExtractAllSecurity:
    def test_flat_archive_no_wrapper(self, tmp_path: Path) -> None:
        """Without a single common root files land directly in extract_dir."""
        buf = _make_tar(
            [_reg("a.txt"), _reg("b.txt")],
            {"a.txt": b"aaa", "b.txt": b"bbb"},
        )
        _tar_extract_all(buf, tmp_path)
        assert (tmp_path / "a.txt").read_bytes() == b"aaa"
        assert (tmp_path / "b.txt").read_bytes() == b"bbb"

    def test_directory_member_extracted(self, tmp_path: Path) -> None:
        buf = _make_tar([_dir("subdir/")])
        _tar_extract_all(buf, tmp_path)
        assert (tmp_path / "subdir").is_dir()

    def test_symlink_within_dest_extracted(self, tmp_path: Path) -> None:
        buf = _make_tar(
            [_reg("target.txt"), _sym("link.txt", "target.txt")],
            {"target.txt": b"data"},
        )
        _tar_extract_all(buf, tmp_path)
        assert (tmp_path / "link.txt").exists()

    def test_path_traversal_skipped(self, tmp_path: Path) -> None:
        """Member resolving outside extract_dir via .. is silently skipped."""
        info = tarfile.TarInfo(name="sub/../../escape.txt")
        info.type = tarfile.REGTYPE
        info.size = 5
        info.mode = 0o644
        buf = io.BytesIO()
        with tarfile.open(fileobj=buf, mode="w") as tf:
            tf.addfile(info, io.BytesIO(b"OOPS!"))
        buf.seek(0)
        _tar_extract_all(buf, tmp_path)
        assert not (tmp_path.parent / "escape.txt").exists()
        assert not list(tmp_path.rglob("escape.txt"))

    def test_absolute_symlink_target_skipped(self, tmp_path: Path) -> None:
        """Symlink pointing to an absolute path is silently skipped."""
        buf = _make_tar(
            [_reg("real.txt"), _sym("danger.lnk", "/etc/passwd")],
            {"real.txt": b"ok"},
        )
        _tar_extract_all(buf, tmp_path)
        assert not (tmp_path / "danger.lnk").exists()

    def test_symlink_escaping_dest_skipped(self, tmp_path: Path) -> None:
        """Symlink whose resolved path exits extract_dir is silently skipped."""
        buf = _make_tar([_sym("up.lnk", "../outside.txt")])
        _tar_extract_all(buf, tmp_path)
        assert not (tmp_path / "up.lnk").exists()

    def test_special_file_skipped(self, tmp_path: Path) -> None:
        """Character-device and other special-file members are silently skipped."""
        buf = _make_tar([_special("chardev")])
        _tar_extract_all(buf, tmp_path)
        assert not (tmp_path / "chardev").exists()

    @pytest.mark.skipif(
        os.name == "nt", reason="Windows has no POSIX executable permission bit"
    )
    def test_executable_bit_preserved(self, tmp_path: Path) -> None:
        """User-executable bit is kept for explicitly executable files."""
        info = _reg("script.sh")
        info.mode = 0o755
        buf = _make_tar([info], {"script.sh": b"#!/bin/sh"})
        _tar_extract_all(buf, tmp_path)
        assert (tmp_path / "script.sh").stat().st_mode & 0o100  # S_IXUSR

    def test_non_executable_exec_bits_stripped(self, tmp_path: Path) -> None:
        """Exec bits are removed when S_IXUSR is not set."""
        info = _reg("data.bin")
        info.mode = 0o654  # group/other exec present, user exec absent
        buf = _make_tar([info], {"data.bin": b"\x00"})
        _tar_extract_all(buf, tmp_path)
        mode = (tmp_path / "data.bin").stat().st_mode
        assert not (mode & 0o111)  # all exec bits cleared


# ---------------------------------------------------------------------------
# ZIP archive helper
# ---------------------------------------------------------------------------


def _make_zip(entries: list[tuple[str, str | bytes]]) -> io.BytesIO:
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as zf:
        for name, content in entries:
            zf.writestr(name, content)
    buf.seek(0)
    return buf


# ---------------------------------------------------------------------------
# _zip_extract_all
# ---------------------------------------------------------------------------


class TestZipExtractAll:
    def test_basic_extraction_strips_wrapper(self, tmp_path: Path) -> None:
        buf = _make_zip([("wrapper/file.txt", "hello")])
        _zip_extract_all(buf, tmp_path)
        assert (tmp_path / "file.txt").read_text() == "hello"

    def test_flat_archive_no_wrapper(self, tmp_path: Path) -> None:
        buf = _make_zip([("a.txt", "aaa"), ("b.txt", "bbb")])
        _zip_extract_all(buf, tmp_path)
        assert (tmp_path / "a.txt").read_text() == "aaa"
        assert (tmp_path / "b.txt").read_text() == "bbb"

    def test_wrapper_root_entry_skipped(self, tmp_path: Path) -> None:
        """The wrapper directory entry itself (step 3a) does not appear in dest."""
        buf = _make_zip([("wrapper/", ""), ("wrapper/file.txt", "content")])
        _zip_extract_all(buf, tmp_path)
        assert (tmp_path / "file.txt").read_text() == "content"
        assert not (tmp_path / "wrapper").exists()

    def test_path_traversal_raises(self, tmp_path: Path) -> None:
        # Two members with different roots so _detect_archive_root returns None
        # and strip_prefix is not applied, leaving "../escape.txt" to hit the
        # commonpath safety check directly.
        buf = _make_zip([("safe.txt", "ok"), ("../escape.txt", "bad")])
        with pytest.raises(ValueError, match="Unsafe path"):
            _zip_extract_all(buf, tmp_path)

    def test_multiple_files_extracted(self, tmp_path: Path) -> None:
        entries = [(f"root/{c}.txt", c * 3) for c in "abc"]
        buf = _make_zip(entries)
        _zip_extract_all(buf, tmp_path)
        for c in "abc":
            assert (tmp_path / f"{c}.txt").read_text() == c * 3


# ---------------------------------------------------------------------------
# archive_extract_all dispatch
# ---------------------------------------------------------------------------


def _gzip_tar_bytes(entries: dict[str, bytes]) -> bytes:
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz") as tf:
        for name, content in entries.items():
            info = tarfile.TarInfo(name=name)
            info.size = len(content)
            info.mode = 0o644
            tf.addfile(info, io.BytesIO(content))
    return buf.getvalue()


class TestArchiveExtractAll:
    def test_path_input_gzip_tar(self, tmp_path: Path) -> None:
        archive = tmp_path / "test.tar.gz"
        archive.write_bytes(_gzip_tar_bytes({"file.txt": b"hello"}))
        dest = tmp_path / "out"
        dest.mkdir()
        archive_extract_all(archive, dest)
        assert (dest / "file.txt").read_bytes() == b"hello"

    def test_buffered_reader_input(self, tmp_path: Path) -> None:
        archive = tmp_path / "test.tar.gz"
        archive.write_bytes(_gzip_tar_bytes({"file.txt": b"data"}))
        dest = tmp_path / "out"
        dest.mkdir()
        with archive.open("rb") as f:  # io.BufferedReader
            archive_extract_all(f, dest)
        assert (dest / "file.txt").read_bytes() == b"data"

    def test_rawio_input(self, tmp_path: Path) -> None:
        archive = tmp_path / "test.tar.gz"
        archive.write_bytes(_gzip_tar_bytes({"file.txt": b"raw"}))
        dest = tmp_path / "out"
        dest.mkdir()
        archive_extract_all(io.FileIO(archive), dest)
        assert (dest / "file.txt").read_bytes() == b"raw"

    def test_zip_dispatched(self, tmp_path: Path) -> None:
        archive = tmp_path / "test.zip"
        archive.write_bytes(_make_zip([("file.txt", "hi")]).getvalue())
        dest = tmp_path / "out"
        dest.mkdir()
        archive_extract_all(archive, dest)
        assert (dest / "file.txt").read_text() == "hi"

    def test_progress_callback_passed_through(self, tmp_path: Path) -> None:
        """The progress kwarg reaches the dispatched extractor."""
        archive = tmp_path / "test.tar.gz"
        archive.write_bytes(_gzip_tar_bytes({"file.txt": b"hello"}))
        dest = tmp_path / "out"
        dest.mkdir()
        fractions: list[float] = []
        archive_extract_all(archive, dest, progress=fractions.append)
        assert fractions[-1] == 1
        assert (dest / "file.txt").read_bytes() == b"hello"

    def test_invalid_type_raises_type_error(self) -> None:
        with pytest.raises(TypeError, match="archive must be"):
            archive_extract_all(42, ".")  # type: ignore[arg-type]

    def test_unsupported_format_raises_value_error(self, tmp_path: Path) -> None:
        bad = tmp_path / "bad.bin"
        bad.write_bytes(b"\x00\x01\x02\x03\x04\x05\x06")
        with pytest.raises(ValueError, match="Unsupported archive format"):
            archive_extract_all(bad, tmp_path)


# ---------------------------------------------------------------------------
# download_from_mirrors / download_with_resume
# ---------------------------------------------------------------------------


def _mock_response(
    content: bytes, ok: bool = True, status: int | None = None
) -> MagicMock:
    """A fake requests response. The HTTPError carries the response (as
    ``raise_for_status`` on a real response) so the transient classifier
    can see its ``status``; failures default to a permanent 404."""
    if status is None:
        status = 200 if ok else 404
    r = MagicMock()
    r.__enter__.return_value = r
    r.__exit__.return_value = False
    r.status_code = status
    r.ok = ok
    if ok:
        r.raise_for_status.return_value = None
    else:
        r.raise_for_status.side_effect = req.HTTPError(str(status), response=r)
    r.headers = {"content-length": "0"}  # suppress ProgressBar
    r.iter_content.return_value = [content] if content else []
    return r


def _interrupted_response(content: bytes, etag: str | None = None) -> MagicMock:
    """A response whose body yields ``content`` and then drops mid-stream.

    ``etag`` makes the response resumable: without a validator the retry
    logic restarts from zero rather than stitching unverified bytes.
    """

    def body(chunk_size):
        yield content
        raise req.exceptions.ChunkedEncodingError("connection dropped")

    r = _mock_response(b"")
    if etag is not None:
        r.headers = {**r.headers, "ETag": etag}
    r.iter_content.side_effect = body
    return r


def _resumed_response(content: bytes) -> MagicMock:
    """An HTTP 206 response continuing an interrupted download."""
    r = _mock_response(content)
    r.status_code = 206
    return r


class TestOpenRanged:
    def test_fresh_download_sends_no_range(self) -> None:
        with patch("requests.get", return_value=_mock_response(b"x")) as mock_get:
            resp, offset = framework_helpers._open_ranged("https://e.com/f", 0, 30)
        assert offset == 0
        assert mock_get.call_args[1]["headers"] == {}
        assert resp is mock_get.return_value

    def test_resume_kept_on_206(self) -> None:
        with patch("requests.get", return_value=_resumed_response(b"x")):
            _, offset = framework_helpers._open_ranged("https://e.com/f", 7, 30)
        assert offset == 7

    def test_resume_downgraded_on_200(self) -> None:
        """A server that ignores the Range header forces a restart."""
        with patch("requests.get", return_value=_mock_response(b"x")):
            _, offset = framework_helpers._open_ranged("https://e.com/f", 7, 30)
        assert offset == 0

    def test_http_error_closes_response_and_raises(self) -> None:
        r = _mock_response(b"", ok=False)
        with (
            patch("requests.get", return_value=r),
            pytest.raises(req.HTTPError),
        ):
            framework_helpers._open_ranged("https://e.com/f", 0, 30)
        r.close.assert_called_once()

    def test_connect_error_propagates(self) -> None:
        with (
            patch("requests.get", side_effect=req.ConnectionError("refused")),
            pytest.raises(req.ConnectionError),
        ):
            framework_helpers._open_ranged("https://e.com/f", 0, 30)


class TestDownloadWithResume:
    def test_downloads_and_renames(self, tmp_path: Path) -> None:
        dest = tmp_path / "tool.tar.gz"
        with patch("requests.get", return_value=_mock_response(b"data")) as mock_get:
            download_with_resume("https://example.com/t", dest)
        assert dest.read_bytes() == b"data"
        assert not (tmp_path / "tool.tar.gz.part").exists()
        # a fresh download must not send a Range header
        assert "Range" not in mock_get.call_args[1]["headers"]

    def test_mid_stream_drop_resumes_with_range(self, tmp_path: Path) -> None:
        dest = tmp_path / "tool.tar.gz"
        first = _interrupted_response(b"1234", etag='"v1"')
        first.headers = {**first.headers, "content-length": "8"}
        with patch(
            "requests.get",
            side_effect=[first, _resumed_response(b"5678")],
        ) as mock_get:
            download_with_resume("https://example.com/t", dest)
        # earlier bytes were kept, remainder appended conditionally
        assert dest.read_bytes() == b"12345678"
        assert mock_get.call_args_list[1][1]["headers"] == {
            "Range": "bytes=4-",
            "If-Range": '"v1"',
        }

    def test_unverifiable_drop_without_length_restarts(self, tmp_path: Path) -> None:
        """A validator alone is not enough to stitch when nothing can prove
        the stitched file complete (no sha/size and no content-length)."""
        dest = tmp_path / "tool.tar.gz"
        with patch(
            "requests.get",
            side_effect=[
                _interrupted_response(b"1234", etag='"v1"'),
                _mock_response(b"full"),
            ],
        ) as mock_get:
            download_with_resume("https://example.com/t", dest)
        assert dest.read_bytes() == b"full"
        assert "Range" not in mock_get.call_args_list[1][1]["headers"]

    def test_resumed_clean_but_short_body_discarded(self, tmp_path: Path) -> None:
        """A resumed stream that ends cleanly but short of the advertised
        total is rejected and re-downloaded, not promoted."""
        dest = tmp_path / "tool.tar.gz"
        first = _interrupted_response(b"abcd", etag='"v1"')
        first.headers = {**first.headers, "content-length": "8"}
        # resume ends cleanly after only 2 of the 4 missing bytes
        short = _resumed_response(b"ef")
        full = _mock_response(b"abcdefgh")
        full.headers = {**full.headers, "content-length": "8"}
        with patch("requests.get", side_effect=[first, short, full]) as mock_get:
            download_with_resume("https://example.com/t", dest)
        assert dest.read_bytes() == b"abcdefgh"
        # the short stitch was discarded; the final attempt started fresh
        assert "Range" not in mock_get.call_args_list[2][1]["headers"]

    def test_unverifiable_drop_without_validator_restarts(self, tmp_path: Path) -> None:
        """No sha/size and no server validator: the retry must not stitch."""
        dest = tmp_path / "tool.tar.gz"
        with patch(
            "requests.get",
            side_effect=[_interrupted_response(b"1234"), _mock_response(b"full")],
        ) as mock_get:
            download_with_resume("https://example.com/t", dest)
        assert dest.read_bytes() == b"full"
        assert "Range" not in mock_get.call_args_list[1][1]["headers"]

    def test_resume_across_invocations_from_part_file(self, tmp_path: Path) -> None:
        """A .part file left by a previous run is resumed, not restarted,
        when sha/size verification will vouch for the stitched result."""
        dest = tmp_path / "tool.tar.gz"
        (tmp_path / "tool.tar.gz.part").write_bytes(b"12345")
        good = hashlib.sha256(b"12345678").hexdigest()
        with patch("requests.get", return_value=_resumed_response(b"678")) as mock_get:
            download_with_resume("https://example.com/t", dest, sha256=good, size=8)
        assert dest.read_bytes() == b"12345678"
        assert mock_get.call_args[1]["headers"] == {"Range": "bytes=5-"}

    def test_unverifiable_leftover_part_file_ignored(self, tmp_path: Path) -> None:
        """Without sha/size there is no way to vouch for a cross-run stitch,
        so a leftover part file starts over."""
        dest = tmp_path / "tool.tar.gz"
        (tmp_path / "tool.tar.gz.part").write_bytes(b"12345")
        with patch("requests.get", return_value=_mock_response(b"fresh")) as mock_get:
            download_with_resume("https://example.com/t", dest)
        assert dest.read_bytes() == b"fresh"
        assert "Range" not in mock_get.call_args[1]["headers"]

    def test_server_without_range_support_restarts(self, tmp_path: Path) -> None:
        """HTTP 200 in response to a Range request truncates and restarts."""
        dest = tmp_path / "tool.tar.gz"
        (tmp_path / "tool.tar.gz.part").write_bytes(b"sta")
        good = hashlib.sha256(b"fresh").hexdigest()
        with patch("requests.get", return_value=_mock_response(b"fresh")) as mock_get:
            download_with_resume("https://example.com/t", dest, sha256=good, size=5)
        # the Range request was sent (verifiable resume) and downgraded
        assert mock_get.call_args[1]["headers"] == {"Range": "bytes=3-"}
        assert dest.read_bytes() == b"fresh"

    def test_size_only_leftover_part_restarts(self, tmp_path: Path) -> None:
        """A size alone cannot detect a same-length content change on the
        server, so a cross-run part without sha256 restarts from zero."""
        dest = tmp_path / "tool.tar.gz"
        (tmp_path / "tool.tar.gz.part").write_bytes(b"12")
        with patch("requests.get", return_value=_mock_response(b"1234")) as mock_get:
            download_with_resume("https://example.com/t", dest, size=4)
        assert "Range" not in mock_get.call_args[1]["headers"]
        assert dest.read_bytes() == b"1234"

    def test_size_only_in_run_drop_resumes_with_validator(self, tmp_path: Path) -> None:
        """Within a run the If-Range validator proves identity, so size-only
        callers still resume mid-stream drops."""
        dest = tmp_path / "tool.tar.gz"
        with patch(
            "requests.get",
            side_effect=[
                _interrupted_response(b"12", etag='"v1"'),
                _resumed_response(b"34"),
            ],
        ) as mock_get:
            download_with_resume("https://example.com/t", dest, size=4)
        assert dest.read_bytes() == b"1234"
        assert mock_get.call_args_list[1][1]["headers"] == {
            "Range": "bytes=2-",
            "If-Range": '"v1"',
        }

    def test_unverifiable_download_logged(
        self, tmp_path: Path, caplog: pytest.LogCaptureFixture
    ) -> None:
        """No sha, no size, no content-length: the download is promoted with
        a debug note (routine for e.g. the constraints host, so not a
        warning) that completeness could not be verified."""
        dest = tmp_path / "tool.tar.gz"
        with (
            caplog.at_level(logging.DEBUG, logger="esphome.framework_helpers"),
            patch("requests.get", return_value=_mock_response(b"data")),
        ):
            download_with_resume("https://example.com/t", dest)
        assert dest.read_bytes() == b"data"
        assert "without any way to verify completeness" in caplog.text

    def test_416_promotes_complete_part_when_size_unknown(self, tmp_path: Path) -> None:
        """sha256-only caller with a byte-complete part file: the server's
        416 confirms nothing is missing, verification promotes in place, and
        the 416 must not loop as a retryable error."""
        dest = tmp_path / "tool.tar.gz"
        (tmp_path / "tool.tar.gz.part").write_bytes(b"data")
        good = hashlib.sha256(b"data").hexdigest()
        r416 = _mock_response(b"", ok=False)
        r416.status_code = 416
        with patch("requests.get", return_value=r416) as mock_get:
            download_with_resume("https://example.com/t", dest, sha256=good)
        assert mock_get.call_count == 1
        r416.close.assert_called_once()
        assert dest.read_bytes() == b"data"

    def test_416_with_corrupt_part_discards_and_redownloads(
        self, tmp_path: Path
    ) -> None:
        dest = tmp_path / "tool.tar.gz"
        (tmp_path / "tool.tar.gz.part").write_bytes(b"bad!")
        good = hashlib.sha256(b"data").hexdigest()
        r416 = _mock_response(b"", ok=False)
        r416.status_code = 416
        with patch(
            "requests.get", side_effect=[r416, _mock_response(b"data")]
        ) as mock_get:
            download_with_resume("https://example.com/t", dest, sha256=good)
        assert "Range" not in mock_get.call_args_list[1][1]["headers"]
        assert dest.read_bytes() == b"data"

    def test_hash_mismatch_discards_and_retries(self, tmp_path: Path) -> None:
        dest = tmp_path / "tool.tar.gz"
        good = hashlib.sha256(b"good").hexdigest()
        with patch(
            "requests.get",
            side_effect=[_mock_response(b"bad!"), _mock_response(b"good")],
        ) as mock_get:
            download_with_resume("https://example.com/t", dest, sha256=good, size=4)
        assert dest.read_bytes() == b"good"
        # the corrupt part file was discarded, so the retry starts fresh
        assert "Range" not in mock_get.call_args_list[1][1]["headers"]

    def test_size_mismatch_discards_part(self, tmp_path: Path) -> None:
        dest = tmp_path / "tool.tar.gz"
        with (
            patch("requests.get", return_value=_mock_response(b"xx")),
            pytest.raises(EsphomeError, match="after 2 attempts"),
        ):
            download_with_resume("https://example.com/t", dest, size=99, attempts=2)
        assert not (tmp_path / "tool.tar.gz.part").exists()
        assert not dest.exists()

    def test_attempts_exhausted_keeps_part_file(self, tmp_path: Path) -> None:
        """Mid-stream failures keep the partial file so a later run resumes."""
        dest = tmp_path / "tool.tar.gz"
        first = _interrupted_response(b"12", etag='"v1"')
        first.headers = {**first.headers, "content-length": "4"}
        second = _interrupted_response(b"34")
        second.status_code = 206
        with (
            patch("requests.get", side_effect=[first, second]),
            pytest.raises(EsphomeError, match="after 2 attempts"),
        ):
            download_with_resume("https://example.com/t", dest, attempts=2)
        assert (tmp_path / "tool.tar.gz.part").read_bytes() == b"1234"

    def test_multiple_drops_accumulate_across_attempts(self, tmp_path: Path) -> None:
        """Each attempt appends its bytes; three partial responses complete
        the file."""
        dest = tmp_path / "tool.tar.gz"
        first = _interrupted_response(b"ab", etag='"v1"')
        first.headers = {**first.headers, "content-length": "6"}
        second = _interrupted_response(b"cd")
        second.status_code = 206
        third = _resumed_response(b"ef")
        with patch(
            "requests.get",
            side_effect=[first, second, third],
        ) as mock_get:
            download_with_resume("https://example.com/t", dest)
        assert dest.read_bytes() == b"abcdef"
        expected = {"Range": "bytes=2-", "If-Range": '"v1"'}
        assert mock_get.call_args_list[1][1]["headers"] == expected
        expected = {"Range": "bytes=4-", "If-Range": '"v1"'}
        assert mock_get.call_args_list[2][1]["headers"] == expected

    def test_connect_error_then_success(self, tmp_path: Path) -> None:
        """A connect error (no response at all) consumes an attempt and the
        next attempt succeeds."""
        dest = tmp_path / "tool.tar.gz"
        with patch(
            "requests.get",
            side_effect=[req.ConnectionError("refused"), _mock_response(b"data")],
        ):
            download_with_resume("https://example.com/t", dest)
        assert dest.read_bytes() == b"data"

    def test_http_error_keeps_part_file(self, tmp_path: Path) -> None:
        """A transient HTTP error (e.g. 503) must not discard resume state."""
        dest = tmp_path / "tool.tar.gz"
        (tmp_path / "tool.tar.gz.part").write_bytes(b"keep")
        error = _mock_response(b"", ok=False)
        error.status_code = 503
        with (
            patch("requests.get", return_value=error),
            pytest.raises(EsphomeError, match="after 1 attempts"),
        ):
            download_with_resume("https://example.com/t", dest, attempts=1)
        assert (tmp_path / "tool.tar.gz.part").read_bytes() == b"keep"

    def test_creates_missing_parent_directories(self, tmp_path: Path) -> None:
        dest = tmp_path / "dist" / "nested" / "tool.tar.gz"
        with patch("requests.get", return_value=_mock_response(b"data")):
            download_with_resume("https://example.com/t", dest)
        assert dest.read_bytes() == b"data"

    def test_verifies_both_size_and_sha(self, tmp_path: Path) -> None:
        dest = tmp_path / "tool.tar.gz"
        good = hashlib.sha256(b"data").hexdigest()
        with patch("requests.get", return_value=_mock_response(b"data")):
            download_with_resume("https://example.com/t", dest, sha256=good, size=4)
        assert dest.read_bytes() == b"data"

    def test_corrupt_partial_resumed_then_discarded_then_redownloaded(
        self, tmp_path: Path
    ) -> None:
        """The full recovery cycle for a corrupted partial download: the
        resume completes it, verification fails, the poisoned part file is
        discarded, and the next attempt re-downloads from scratch."""
        dest = tmp_path / "tool.tar.gz"
        # a previous run left a corrupted 4-byte prefix behind
        (tmp_path / "tool.tar.gz.part").write_bytes(b"BAD!")
        good = hashlib.sha256(b"data66").hexdigest()
        with patch(
            "requests.get",
            side_effect=[
                _resumed_response(b"66"),  # resume "completes" the bad part
                _mock_response(b"data66"),  # clean retry from zero
            ],
        ) as mock_get:
            download_with_resume("https://example.com/t", dest, sha256=good, size=6)
        # first attempt resumed at the corrupt offset, failed verification;
        # second attempt started fresh (no Range header) and succeeded
        assert mock_get.call_args_list[0][1]["headers"] == {"Range": "bytes=4-"}
        assert "Range" not in mock_get.call_args_list[1][1]["headers"]
        assert dest.read_bytes() == b"data66"
        assert not (tmp_path / "tool.tar.gz.part").exists()

    def test_existing_dest_passing_verification_kept(self, tmp_path: Path) -> None:
        """A dest completed by an earlier run is reused without any request."""
        dest = tmp_path / "tool.tar.gz"
        dest.write_bytes(b"data")
        good = hashlib.sha256(b"data").hexdigest()
        with patch("requests.get") as mock_get:
            download_with_resume("https://example.com/t", dest, sha256=good, size=4)
        mock_get.assert_not_called()
        assert dest.read_bytes() == b"data"

    @pytest.mark.parametrize(
        "stale",
        [
            pytest.param(b"corrupt!", id="wrong-size"),
            pytest.param(b"bad!", id="right-size-wrong-hash"),
        ],
    )
    def test_existing_dest_failing_verification_redownloaded(
        self, tmp_path: Path, stale: bytes
    ) -> None:
        dest = tmp_path / "tool.tar.gz"
        dest.write_bytes(stale)
        good = hashlib.sha256(b"data").hexdigest()
        with patch("requests.get", return_value=_mock_response(b"data")):
            download_with_resume("https://example.com/t", dest, sha256=good, size=4)
        assert dest.read_bytes() == b"data"

    def test_existing_dest_with_size_only_kept(self, tmp_path: Path) -> None:
        dest = tmp_path / "tool.tar.gz"
        dest.write_bytes(b"data")
        with patch("requests.get") as mock_get:
            download_with_resume("https://example.com/t", dest, size=4)
        mock_get.assert_not_called()

    def test_existing_dest_with_sha_only_kept(self, tmp_path: Path) -> None:
        """sha-only verification also authorizes reusing a completed dest."""
        dest = tmp_path / "tool.tar.gz"
        dest.write_bytes(b"data")
        good = hashlib.sha256(b"data").hexdigest()
        with patch("requests.get") as mock_get:
            download_with_resume("https://example.com/t", dest, sha256=good)
        mock_get.assert_not_called()

    def test_meta_write_failure_is_best_effort(self, tmp_path: Path) -> None:
        """A failure to persist the resume sidecar must not fail the
        download itself."""
        dest = tmp_path / "f.tar.xz"
        first = _mock_response(b"data")
        first.headers = {**first.headers, "ETag": '"v1"', "content-length": "4"}
        with (
            patch("requests.get", return_value=first),
            patch.object(Path, "write_text", side_effect=OSError("read-only")),
        ):
            download_with_resume("https://example.com/f", dest)
        assert dest.read_bytes() == b"data"

    def test_meta_sidecar_written_and_removed(self, tmp_path: Path) -> None:
        """The validator sidecar appears while downloading and is cleaned up
        with the promotion."""
        dest = tmp_path / "f.tar.xz"
        meta = tmp_path / "f.tar.xz.part.meta"
        seen: list[bool] = []
        first = _interrupted_response(b"1234", etag='"v1"')
        first.headers = {**first.headers, "content-length": "8"}
        responses = [first]

        def get(*args: object, **kwargs: object) -> MagicMock:
            if responses:
                return responses.pop(0)
            # the resume request: the sidecar written by the first response
            # must already be on disk at this point
            seen.append(meta.is_file())
            return _resumed_response(b"5678")

        with patch("requests.get", side_effect=get):
            download_with_resume("https://example.com/f", dest)
        assert dest.read_bytes() == b"12345678"
        assert seen == [True]  # sidecar existed during the resume attempt
        assert not meta.exists()  # cleaned up on success

    def test_locked_promotion_keeps_verified_part(self, tmp_path: Path) -> None:
        """A rename that stays blocked (e.g. a long-lived Windows file lock)
        must not delete the verified download; the next attempt retries just
        the rename without touching the network."""
        dest = tmp_path / "tool.tar.gz"
        good = hashlib.sha256(b"data").hexdigest()
        with (
            patch("requests.get", return_value=_mock_response(b"data")) as mock_get,
            patch(
                "esphome.framework_helpers.rename_with_retry",
                side_effect=[PermissionError("locked"), None],
            ) as rename,
        ):
            download_with_resume("https://example.com/t", dest, sha256=good, size=4)
        # one download; the second attempt only redid the rename
        assert mock_get.call_count == 1
        assert rename.call_count == 2

    def test_locked_promotion_exhausted_keeps_part_for_next_run(
        self, tmp_path: Path
    ) -> None:
        dest = tmp_path / "tool.tar.gz"
        good = hashlib.sha256(b"data").hexdigest()
        with (
            patch("requests.get", return_value=_mock_response(b"data")),
            patch(
                "esphome.framework_helpers.rename_with_retry",
                side_effect=PermissionError("locked"),
            ),
            pytest.raises(EsphomeError, match="after 1 attempts"),
        ):
            download_with_resume(
                "https://example.com/t", dest, sha256=good, size=4, attempts=1
            )
        # the verified bytes survive for the next run
        assert (tmp_path / "tool.tar.gz.part").read_bytes() == b"data"

    def test_meta_sidecar_resumes_across_runs_without_sha(self, tmp_path: Path) -> None:
        """A later run resumes an unfinished download using the validator the
        first run stored — the cross-run fix for the framework tarball."""
        dest = tmp_path / "f.tar.xz"
        (tmp_path / "f.tar.xz.part").write_bytes(b"1234")
        (tmp_path / "f.tar.xz.part.meta").write_text(
            json.dumps(
                {"url": "https://example.com/f", "validator": '"v1"', "total": 8}
            )
        )
        with patch("requests.get", return_value=_resumed_response(b"5678")) as mock_get:
            download_with_resume("https://example.com/f", dest)
        assert dest.read_bytes() == b"12345678"
        assert mock_get.call_args[1]["headers"] == {
            "Range": "bytes=4-",
            "If-Range": '"v1"',
        }

    def test_meta_sidecar_for_other_url_ignored(self, tmp_path: Path) -> None:
        """Metadata from a different mirror URL must not authorize a stitch."""
        dest = tmp_path / "f.tar.xz"
        (tmp_path / "f.tar.xz.part").write_bytes(b"1234")
        (tmp_path / "f.tar.xz.part.meta").write_text(
            json.dumps({"url": "https://other.com/f", "validator": '"v1"', "total": 8})
        )
        full = _mock_response(b"12345678")
        with patch("requests.get", return_value=full) as mock_get:
            download_with_resume("https://example.com/f", dest)
        assert "Range" not in mock_get.call_args[1]["headers"]
        assert dest.read_bytes() == b"12345678"

    def test_complete_part_file_promoted_without_network(self, tmp_path: Path) -> None:
        """A .part holding every byte (killed between write and rename) is
        verified in place and promoted; no request is made, so no 416 loop."""
        dest = tmp_path / "tool.tar.gz"
        (tmp_path / "tool.tar.gz.part").write_bytes(b"data")
        good = hashlib.sha256(b"data").hexdigest()
        with patch("requests.get") as mock_get:
            download_with_resume("https://example.com/t", dest, sha256=good, size=4)
        mock_get.assert_not_called()
        assert dest.read_bytes() == b"data"

    def test_complete_but_corrupt_part_file_redownloaded(self, tmp_path: Path) -> None:
        """A full-size .part with a wrong hash is discarded and re-downloaded
        from scratch."""
        dest = tmp_path / "tool.tar.gz"
        (tmp_path / "tool.tar.gz.part").write_bytes(b"bad!")
        good = hashlib.sha256(b"data").hexdigest()
        with patch("requests.get", return_value=_mock_response(b"data")) as mock_get:
            download_with_resume("https://example.com/t", dest, sha256=good, size=4)
        assert "Range" not in mock_get.call_args[1]["headers"]
        assert dest.read_bytes() == b"data"

    def test_oversized_part_file_discarded(self, tmp_path: Path) -> None:
        """A .part larger than the expected size fails verification and is
        replaced by a fresh download."""
        dest = tmp_path / "tool.tar.gz"
        (tmp_path / "tool.tar.gz.part").write_bytes(b"toolong")
        good = hashlib.sha256(b"data").hexdigest()
        with patch("requests.get", return_value=_mock_response(b"data")):
            download_with_resume("https://example.com/t", dest, sha256=good, size=4)
        assert dest.read_bytes() == b"data"

    def test_malformed_content_length_degrades_gracefully(self, tmp_path: Path) -> None:
        """A garbage Content-Length must not crash the attempt; it means
        "unknown", so a drop restarts instead of stitching and a clean
        download still succeeds."""
        dest = tmp_path / "tool.tar.gz"
        first = _interrupted_response(b"1234", etag='"v1"')
        first.headers = {**first.headers, "content-length": "explode"}
        retry = _mock_response(b"full")
        retry.headers = {**retry.headers, "content-length": "explode"}
        with patch("requests.get", side_effect=[first, retry]) as mock_get:
            download_with_resume("https://example.com/t", dest)
        assert dest.read_bytes() == b"full"
        # unknown length -> completeness unprovable -> no resume attempted
        assert "Range" not in mock_get.call_args_list[1][1]["headers"]

    def test_zero_byte_part_file_sends_no_range(self, tmp_path: Path) -> None:
        """An empty leftover part file is a fresh download, not a resume."""
        dest = tmp_path / "tool.tar.gz"
        (tmp_path / "tool.tar.gz.part").write_bytes(b"")
        with patch("requests.get", return_value=_mock_response(b"data")) as mock_get:
            download_with_resume("https://example.com/t", dest)
        assert mock_get.call_args[1]["headers"] == {}
        assert dest.read_bytes() == b"data"

    def test_progress_callback_reports_absolute_bytes(self, tmp_path: Path) -> None:
        """With a callback no bar is drawn; the callback sees the running
        byte count of this file, then its final verified size."""
        dest = tmp_path / "tool.tar.gz"
        resp = _mock_response(b"")
        resp.headers = {"content-length": "7"}
        resp.iter_content.return_value = [b"1234", b"567"]
        seen: list[int] = []
        with (
            patch("requests.get", return_value=resp),
            patch("esphome.framework_helpers.ProgressBar") as bar_cls,
        ):
            download_with_resume(
                "https://example.com/t", dest, size=7, progress=seen.append
            )
        assert seen == [0, 4, 7, 7]
        bar_cls.assert_not_called()

    def test_progress_callback_seeds_with_resume_offset(self, tmp_path: Path) -> None:
        dest = tmp_path / "tool.tar.gz"
        (tmp_path / "tool.tar.gz.part").write_bytes(b"12345")
        good = hashlib.sha256(b"12345678").hexdigest()
        seen: list[int] = []
        with patch("requests.get", return_value=_resumed_response(b"678")):
            download_with_resume(
                "https://example.com/t", dest, sha256=good, size=8, progress=seen.append
            )
        assert seen[0] == 5
        assert seen[-1] == 8

    def test_progress_callback_credits_already_complete_download(
        self, tmp_path: Path
    ) -> None:
        """A verified dest from an earlier run still counts toward the batch."""
        dest = tmp_path / "tool.tar.gz"
        dest.write_bytes(b"12345678")
        seen: list[int] = []
        with patch("requests.get") as mock_get:
            download_with_resume(
                "https://example.com/t", dest, size=8, progress=seen.append
            )
        mock_get.assert_not_called()
        assert seen == [8]


def test_run_batch_downloads_ctrl_c_aborts_in_flight_jobs() -> None:
    """Ctrl-C cancels in-flight downloads at their next tick instead of
    letting non-daemon workers download to completion."""
    started = threading.Event()
    ticks: list[int] = []

    def interrupter(tracker) -> None:
        started.wait(5)
        raise KeyboardInterrupt

    def slow_download(tracker) -> None:
        started.set()
        for i in range(500):
            tracker(i)
            ticks.append(i)
            time.sleep(0.01)

    t0 = time.monotonic()
    with pytest.raises(KeyboardInterrupt):
        run_batch_downloads(
            "Downloading",
            [("boom", 0, interrupter), ("slow", 0, slow_download)],
            max_workers=2,
        )
    # Uncancelled, slow_download alone takes ~5s
    assert time.monotonic() - t0 < 3
    assert len(ticks) < 500


def test_cancellation_escapes_broad_except_in_fetch() -> None:
    """A fetch that wraps its work in except Exception cannot swallow the
    Ctrl-C sentinel (it is a BaseException)."""
    from esphome.framework_helpers import _BatchDownloadCancelled

    started = threading.Event()
    swallowed = []

    def interrupter(tracker) -> None:
        started.wait(5)
        raise KeyboardInterrupt

    def greedy_fetch(tracker) -> None:
        started.set()
        try:
            for i in range(500):
                tracker(i)
                time.sleep(0.01)
        except Exception as err:  # noqa: BLE001  # pylint: disable=broad-exception-caught
            swallowed.append(err)

    t0 = time.monotonic()
    with pytest.raises(KeyboardInterrupt):
        run_batch_downloads(
            "Downloading",
            [("boom", 0, interrupter), ("greedy", 0, greedy_fetch)],
            max_workers=2,
        )
    assert time.monotonic() - t0 < 3
    assert not swallowed
    assert issubclass(_BatchDownloadCancelled, BaseException)
    assert not issubclass(_BatchDownloadCancelled, Exception)


def test_logging_guard_ends_the_bar_row_before_a_record() -> None:
    r"""A worker warning gets its own line instead of the bar's \r row."""
    stream = io.StringIO()
    stream.isatty = lambda: True  # type: ignore[method-assign]
    with patch("esphome.helpers.sys.stderr", stream):
        progress = _BatchDownloadProgress("Downloading", 10)
        progress.tracker()(5)
        with progress.logging_guard():
            logging.getLogger("esphome.test").warning("mirror retry")
        # The partial 50% frame ended its line before the record was emitted
        assert stream.getvalue().endswith("50% \n")
        # And the next tick redraws the frame on a fresh row
        progress.tracker()(2)
        assert stream.getvalue().endswith("70% ")


def test_logging_guard_without_a_bar_is_a_no_op() -> None:
    """An unknown total draws no bar; the guard passes records through."""
    progress = _BatchDownloadProgress("Downloading", 0)
    with progress.logging_guard():
        logging.getLogger("esphome.test").warning("plain record")


def test_cancellable_sleep_sleeps_between_ticks() -> None:
    """An uncancelled backoff actually waits out its delay in slices."""
    from esphome.framework_helpers import _cancellable_sleep

    ticks: list[int] = []
    t0 = time.monotonic()
    _cancellable_sleep(0.05, ticks.append, 3)
    assert time.monotonic() - t0 >= 0.05
    assert ticks and all(t == 3 for t in ticks)


def test_cancellable_sleep_aborts_at_the_tick() -> None:
    """A backoff sleep observes the cancellation raise promptly."""
    from esphome.framework_helpers import _BatchDownloadCancelled, _cancellable_sleep

    def cancelled_tick(done: int) -> None:
        raise _BatchDownloadCancelled

    t0 = time.monotonic()
    with pytest.raises(_BatchDownloadCancelled):
        _cancellable_sleep(30, cancelled_tick, 0)
    assert time.monotonic() - t0 < 1


class Test_BatchDownloadProgress:
    def test_sums_trackers_into_one_bar(self) -> None:
        with patch("esphome.framework_helpers.ProgressBar") as bar_cls:
            progress = _BatchDownloadProgress("Downloading", 100)
            a = progress.tracker()
            b = progress.tracker()
            a(10)
            b(20)
            a(30)
            a(0)  # a restart from zero takes that file's bytes back out
        bar_cls.assert_called_once_with("Downloading")
        updates = [c[0][0] for c in bar_cls.return_value.update.call_args_list]
        assert updates == [0.1, 0.3, 0.5, 0.2]

    def test_clamps_at_one(self) -> None:
        """Sizes are advisory; an over-delivering server never pushes past 100%."""
        with patch("esphome.framework_helpers.ProgressBar") as bar_cls:
            progress = _BatchDownloadProgress("Downloading", 10)
            progress.tracker()(25)
        assert bar_cls.return_value.update.call_args[0][0] == 1

    def test_unknown_total_draws_nothing(self) -> None:
        with patch("esphome.framework_helpers.ProgressBar") as bar_cls:
            progress = _BatchDownloadProgress("Downloading", 0)
            progress.tracker()(5)
            progress.done()
        bar_cls.assert_not_called()

    def test_done_ends_an_unfinished_bar(self) -> None:
        """A batch that stops short of 100% (a failed archive) still ends its
        line so the next log message starts on a fresh row."""
        stream = io.StringIO()
        stream.isatty = lambda: True  # type: ignore[method-assign]
        with patch("esphome.helpers.sys.stderr", stream):
            progress = _BatchDownloadProgress("Downloading", 10)
            progress.tracker()(5)
            progress.done()
        assert stream.getvalue().endswith("50% \n")

    def test_done_before_any_frame_writes_nothing(self) -> None:
        """A batch aborted before any tracker fired must not emit a stray
        newline for a bar that was never drawn."""
        stream = io.StringIO()
        stream.isatty = lambda: True  # type: ignore[method-assign]
        with patch("esphome.helpers.sys.stderr", stream):
            _BatchDownloadProgress("Downloading", 10).done()
        assert stream.getvalue() == ""

    def test_done_after_full_bar_adds_nothing(self) -> None:
        stream = io.StringIO()
        stream.isatty = lambda: True  # type: ignore[method-assign]
        with patch("esphome.helpers.sys.stderr", stream):
            progress = _BatchDownloadProgress("Downloading", 10)
            progress.tracker()(10)
            progress.done()
        assert stream.getvalue().endswith("100% Done...\r\n")


class TestDownloadFromMirrors:
    def test_success_returns_url_and_writes_content(self, tmp_path: Path) -> None:
        target = tmp_path / "out.bin"
        with patch(
            "requests.get",
            return_value=_mock_response(b"filedata"),
        ):
            url = download_from_mirrors(["https://example.com/f"], {}, target)
        assert url == "https://example.com/f"
        assert target.read_bytes() == b"filedata"

    def test_progress_callback_reports_bytes(self, tmp_path: Path) -> None:
        """The library prefetch's production path: the mirror download ticks
        the caller's tracker instead of drawing its own bar."""
        target = tmp_path / "f.bin"
        ticks: list[int] = []
        with patch(
            "requests.get",
            return_value=_mock_response(b"filedata"),
        ):
            url = download_from_mirrors(
                ["https://example.com/f"], {}, target, progress=ticks.append
            )
        assert url == "https://example.com/f"
        assert target.read_bytes() == b"filedata"
        assert ticks and ticks[-1] == len(b"filedata")

    def test_substitutions_applied_to_url(self, tmp_path: Path) -> None:
        with patch(
            "requests.get",
            return_value=_mock_response(b"x"),
        ) as mock_get:
            download_from_mirrors(
                ["https://example.com/{VERSION}.bin"],
                {"VERSION": "1.2.3"},
                tmp_path / "out.bin",
            )
        assert mock_get.call_args[0][0] == "https://example.com/1.2.3.bin"

    def test_template_with_missing_substitution_is_skipped(
        self, tmp_path: Path
    ) -> None:
        """A template referencing an unavailable substitution is skipped, not
        formatted into a bogus URL (e.g. SHORT_VERSION only exists for x.y.0
        framework versions)."""
        with patch(
            "requests.get",
            return_value=_mock_response(b"x"),
        ) as mock_get:
            url = download_from_mirrors(
                [
                    "https://example.com/{SHORT_VERSION}.bin",
                    "https://example.com/{VERSION}.bin",
                ],
                {"VERSION": "1.2.3"},
                tmp_path / "out.bin",
            )
        assert url == "https://example.com/1.2.3.bin"
        assert mock_get.call_count == 1

    def test_all_templates_skipped_raises_esphome_error(self, tmp_path: Path) -> None:
        with (
            patch("requests.get") as mock_get,
            pytest.raises(EsphomeError, match="No mirror URL template matched") as ei,
        ):
            download_from_mirrors(
                ["https://example.com/{MISSING}.bin"],
                {"VERSION": "1.2.3"},
                tmp_path / "out.bin",
            )
        mock_get.assert_not_called()
        # The skipped template and its missing substitution are named
        assert "https://example.com/{MISSING}.bin" in str(ei.value)
        assert "MISSING" in str(ei.value)

    def test_failure_message_includes_skipped_templates(self, tmp_path: Path) -> None:
        """When downloads fail, templates that were skipped for missing
        substitutions are also listed so a typo'd custom mirror is
        attributable."""
        with (
            patch(
                "requests.get",
                return_value=_mock_response(b"", ok=False),
            ),
            pytest.raises(EsphomeError, match="all mirrors") as ei,
        ):
            download_from_mirrors(
                [
                    "https://example.com/{TYPO}.bin",
                    "https://example.com/{VERSION}.bin",
                ],
                {"VERSION": "1.2.3"},
                tmp_path / "out.bin",
            )
        message = str(ei.value)
        assert "https://example.com/1.2.3.bin" in message
        assert (
            "https://example.com/{TYPO}.bin\n    not applicable (TYPO not available)"
            in message
        )

    def test_malformed_template_warns_and_is_reported(
        self, tmp_path: Path, caplog: pytest.LogCaptureFixture
    ) -> None:
        """A structurally malformed template is an authoring error: warned
        about even when another mirror succeeds, and named in the aggregate
        error when everything fails."""
        with (
            patch("requests.get", return_value=_mock_response(b"x")),
            caplog.at_level(logging.WARNING, logger="esphome.framework_helpers"),
        ):
            url = download_from_mirrors(
                ["https://example.com/{oops.bin", "https://example.com/{VERSION}.bin"],
                {"VERSION": "1.2.3"},
                tmp_path / "out.bin",
            )
        assert url == "https://example.com/1.2.3.bin"
        assert "malformed mirror URL template" in caplog.text

        with (
            patch("requests.get", return_value=_mock_response(b"", ok=False)),
            pytest.raises(EsphomeError, match="all mirrors") as ei,
        ):
            download_from_mirrors(
                ["https://example.com/{oops.bin", "https://example.com/{VERSION}.bin"],
                {"VERSION": "1.2.3"},
                tmp_path / "out.bin",
            )
        assert "https://example.com/{oops.bin\n    skipped (ValueError(" in str(
            ei.value
        )

    def test_falls_back_to_second_mirror(self, tmp_path: Path) -> None:
        target = tmp_path / "f.bin"
        with patch(
            "requests.get",
            side_effect=[_mock_response(b"", ok=False), _mock_response(b"second")],
        ):
            url = download_from_mirrors(
                ["https://mirror1.com/f", "https://mirror2.com/f"],
                {},
                target,
            )
        assert url == "https://mirror2.com/f"
        assert target.read_bytes() == b"second"

    def test_mid_stream_drop_resumes_same_mirror(self, tmp_path: Path) -> None:
        """A mid-stream failure retries the same mirror with Range and
        If-Range headers, keeping the bytes already received, before falling
        to the next."""
        first = _interrupted_response(b"1234", etag='"v1"')
        first.headers = {**first.headers, "content-length": "8"}
        target = tmp_path / "f.bin"
        with patch(
            "requests.get",
            side_effect=[first, _resumed_response(b"5678")],
        ) as mock_get:
            url = download_from_mirrors(
                ["https://mirror1.com/f", "https://mirror2.com/f"],
                {},
                target,
            )
        assert url == "https://mirror1.com/f"
        assert target.read_bytes() == b"12345678"
        assert mock_get.call_count == 2
        assert mock_get.call_args_list[1][0][0] == "https://mirror1.com/f"
        # the resume is conditional on the content being unchanged
        assert mock_get.call_args_list[1][1]["headers"] == {
            "Range": "bytes=4-",
            "If-Range": '"v1"',
        }

    def test_path_target_resumes_across_runs(self, tmp_path: Path) -> None:
        """A path target routes through download_with_resume: a part file and
        metadata from a previous run resume instead of restarting."""
        dest = tmp_path / "idf.tar.xz"
        (tmp_path / "idf.tar.xz.part").write_bytes(b"1234")
        (tmp_path / "idf.tar.xz.part.meta").write_text(
            json.dumps(
                {"url": "https://mirror1.com/f", "validator": '"v1"', "total": 8}
            )
        )
        with patch("requests.get", return_value=_resumed_response(b"5678")) as mock_get:
            url = download_from_mirrors(["https://mirror1.com/f"], {}, dest)
        assert url == "https://mirror1.com/f"
        assert dest.read_bytes() == b"12345678"
        assert mock_get.call_args[1]["headers"] == {
            "Range": "bytes=4-",
            "If-Range": '"v1"',
        }

    def test_path_target_falls_back_to_next_mirror(self, tmp_path: Path) -> None:
        dest = tmp_path / "idf.tar.xz"
        with patch(
            "requests.get",
            side_effect=[req.ConnectionError("down"), _mock_response(b"data")],
        ):
            url = download_from_mirrors(
                ["https://mirror1.com/f", "https://mirror2.com/f"], {}, dest
            )
        assert url == "https://mirror2.com/f"
        assert dest.read_bytes() == b"data"

    def test_failed_mirror_leftovers_not_resumed_on_next_mirror(
        self, tmp_path: Path
    ) -> None:
        """A part file left by a mirror that failed all attempts must not be
        stitched onto the next mirror's download (its meta names the other
        URL, so the retry restarts from zero without a Range request)."""
        exhausted = [_interrupted_response(b"AAAA") for _ in range(3)]
        target = tmp_path / "f.bin"
        with patch(
            "requests.get",
            side_effect=exhausted + [_mock_response(b"clean")],
        ) as mock_get:
            url = download_from_mirrors(
                ["https://mirror1.com/f", "https://mirror2.com/f"],
                {},
                target,
            )
        assert url == "https://mirror2.com/f"
        assert target.read_bytes() == b"clean"
        # the second mirror starts fresh, without a Range header
        assert mock_get.call_args_list[3][0][0] == "https://mirror2.com/f"
        assert "Range" not in mock_get.call_args_list[3][1]["headers"]

    def test_all_mirrors_fail_raises_error_listing_every_attempt(
        self, tmp_path: Path
    ) -> None:
        with (
            patch(
                "requests.get",
                return_value=_mock_response(b"", ok=False),
            ),
            pytest.raises(EsphomeError, match="all mirrors") as excinfo,
        ):
            download_from_mirrors(
                ["https://mirror1.com/f", "https://mirror2.com/f"],
                {},
                tmp_path / "out.bin",
            )
        # Every attempted URL appears in the message, and the first mirror's
        # exception (the primary URL, usually the one that matters) is chained.
        assert "https://mirror1.com/f" in str(excinfo.value)
        assert "https://mirror2.com/f" in str(excinfo.value)
        assert isinstance(excinfo.value.__cause__, req.HTTPError)

    def test_empty_mirrors_raises_value_error(self, tmp_path: Path) -> None:
        with pytest.raises(ValueError, match="empty mirrors list"):
            download_from_mirrors([], {}, tmp_path / "out.bin")

    def test_invalid_target_type_raises_type_error(self) -> None:
        with pytest.raises(TypeError, match="target must be"):
            download_from_mirrors(["https://example.com/f"], {}, 42)  # type: ignore[arg-type]

    def test_progress_bar_shown_when_content_length_known(self, tmp_path: Path) -> None:
        r = _mock_response(b"1234567890")
        r.headers = {"content-length": "10"}
        with (
            patch("requests.get", return_value=r),
            patch("esphome.framework_helpers.ProgressBar") as mock_pb,
        ):
            download_from_mirrors(["https://example.com/f"], {}, tmp_path / "out.bin")
        mock_pb.assert_called_once_with("Downloading")
        mock_pb.return_value.update.assert_called()

    def test_empty_chunk_not_written(self, tmp_path: Path) -> None:
        """Empty chunks yielded by iter_content are skipped without writing."""
        r = MagicMock()
        r.__enter__.return_value = r
        r.__exit__.return_value = False
        r.raise_for_status.return_value = None
        r.headers = {"content-length": "0"}
        r.iter_content.return_value = [b""]  # one empty chunk
        target = tmp_path / "out.bin"
        with patch("requests.get", return_value=r):
            download_from_mirrors(["https://example.com/f"], {}, target)
        assert target.exists()
        assert target.read_bytes() == b""

    def test_transient_failure_retries_mirror_sweep(self, tmp_path: Path) -> None:
        """A transient connect error on the only applicable mirror retries the
        whole mirror list with backoff instead of failing the build."""
        target = tmp_path / "idf.tar.xz"
        with (
            patch(
                "requests.get",
                side_effect=[
                    req.ConnectionError("Remote end closed connection"),
                    _mock_response(b"data"),
                ],
            ) as mock_get,
            patch("esphome.framework_helpers.time.sleep") as mock_sleep,
        ):
            url = download_from_mirrors(["https://mirror1.com/f"], {}, target)
        assert url == "https://mirror1.com/f"
        assert target.read_bytes() == b"data"
        assert mock_get.call_count == 2
        mock_sleep.assert_called_once_with(2)

    def test_backoff_tick_reports_partial_bytes(self, tmp_path: Path) -> None:
        """The backoff tick carries the bytes already in the part file, so a
        combined bar holds steady instead of rewinding to zero."""
        dest = tmp_path / "out.bin"
        (tmp_path / "out.bin.part").write_bytes(b"12345")
        ticks: list[int] = []
        with (
            patch(
                "requests.get",
                side_effect=[
                    req.ConnectionError("down"),
                    _mock_response(b"data"),
                ],
            ),
            patch("esphome.framework_helpers._cancellable_sleep") as mock_sleep,
        ):
            download_from_mirrors(
                ["https://mirror1.com/f"], {}, dest, progress=ticks.append
            )
        assert mock_sleep.call_args == call(2, ticks.append, 5)

    def test_permanent_failure_does_not_retry_sweep(self, tmp_path: Path) -> None:
        """An HTTP 404 will not heal on its own; fail after a single pass."""
        with (
            patch(
                "requests.get", return_value=_mock_response(b"", ok=False, status=404)
            ) as mock_get,
            patch("esphome.framework_helpers.time.sleep") as mock_sleep,
            pytest.raises(EsphomeError, match="all mirrors"),
        ):
            download_from_mirrors(["https://mirror1.com/f"], {}, tmp_path / "out.bin")
        assert mock_get.call_count == 1
        mock_sleep.assert_not_called()

    def test_transient_failure_exhausts_sweeps(self, tmp_path: Path) -> None:
        """A persistent transient error gives up after the configured number
        of passes, with doubling backoff, and still lists the attempted URL."""
        with (
            patch("requests.get", side_effect=req.ConnectionError("down")) as mock_get,
            patch("esphome.framework_helpers.time.sleep") as mock_sleep,
            pytest.raises(EsphomeError, match="all mirrors") as ei,
        ):
            download_from_mirrors(["https://mirror1.com/f"], {}, tmp_path / "out.bin")
        assert mock_get.call_count == 5
        assert mock_sleep.call_args_list == [call(2), call(4), call(8), call(16)]
        assert "https://mirror1.com/f" in str(ei.value)

    def test_mixed_permanent_and_transient_retries_sweep(self, tmp_path: Path) -> None:
        """One mirror 404s permanently while another hits a transient error;
        the transient failure makes the whole list worth another pass."""
        dest = tmp_path / "out.bin"
        with (
            patch(
                "requests.get",
                side_effect=[
                    _mock_response(b"", ok=False, status=404),
                    req.ConnectionError("down"),
                    _mock_response(b"", ok=False, status=404),
                    _mock_response(b"data"),
                ],
            ),
            patch("esphome.framework_helpers.time.sleep") as mock_sleep,
        ):
            url = download_from_mirrors(
                ["https://mirror1.com/f", "https://mirror2.com/f"], {}, dest
            )
        assert url == "https://mirror2.com/f"
        assert dest.read_bytes() == b"data"
        mock_sleep.assert_called_once_with(2)

    def test_http_5xx_retries_sweep(self, tmp_path: Path) -> None:
        """A real 5xx (response attached to the HTTPError) is transient."""
        dest = tmp_path / "out.bin"
        with (
            patch(
                "requests.get",
                side_effect=[
                    _mock_response(b"", ok=False, status=503),
                    _mock_response(b"data"),
                ],
            ),
            patch("esphome.framework_helpers.time.sleep") as mock_sleep,
        ):
            url = download_from_mirrors(["https://mirror1.com/f"], {}, dest)
        assert url == "https://mirror1.com/f"
        assert dest.read_bytes() == b"data"
        mock_sleep.assert_called_once_with(2)

    def test_error_reports_failure_modes_from_all_sweeps(self, tmp_path: Path) -> None:
        """A failure mode that changes between sweeps stays in the final
        error; the first failure (the one that started the retries) is
        chained as the cause."""
        with (
            patch(
                "requests.get",
                side_effect=[
                    req.ConnectionError("dropped by middlebox"),
                    _mock_response(b"", ok=False, status=404),
                ],
            ),
            patch("esphome.framework_helpers.time.sleep") as mock_sleep,
            pytest.raises(EsphomeError, match="all mirrors") as ei,
        ):
            download_from_mirrors(["https://mirror1.com/f"], {}, tmp_path / "out.bin")
        assert "dropped by middlebox" in str(ei.value)
        assert "404" in str(ei.value)
        assert isinstance(ei.value.__cause__, req.ConnectionError)
        mock_sleep.assert_called_once_with(2)

    def test_exhausted_mid_stream_attempts_not_swept(self, tmp_path: Path) -> None:
        """A mirror that spent all its mid-stream attempts fails permanently
        instead of re-arming the sweep, and its part file survives so the
        next esphome run resumes it."""
        with (
            patch(
                "requests.get",
                side_effect=[_interrupted_response(b"1234") for _ in range(3)],
            ) as mock_get,
            patch("esphome.framework_helpers.time.sleep") as mock_sleep,
            pytest.raises(EsphomeError, match="after 3 attempts"),
        ):
            download_from_mirrors(["https://mirror1.com/f"], {}, tmp_path / "out.bin")
        assert mock_get.call_count == 3
        mock_sleep.assert_not_called()
        assert (tmp_path / "out.bin.part").exists()

    def test_file_mirror_copies_local_archive(self, tmp_path: Path) -> None:
        """A file:// mirror is served from disk with no network access, the
        template substitution still applies, and the user's file is left
        in place for the caller to delete the copy."""
        source = tmp_path / "mirror" / "esp-idf-1.2.3.tar.xz"
        source.parent.mkdir()
        source.write_bytes(b"archive")
        target = tmp_path / "dist" / "out.tar.xz"
        seen: list[int] = []
        with patch("requests.get") as mock_get:
            url = download_from_mirrors(
                [f"{source.parent.as_uri()}/esp-idf-{{VERSION}}.tar.xz"],
                {"VERSION": "1.2.3"},
                target,
                progress=seen.append,
            )
        assert url == f"{source.as_uri()}"
        assert target.read_bytes() == b"archive"
        assert source.read_bytes() == b"archive"
        assert seen == [len(b"archive")]
        mock_get.assert_not_called()

    def test_missing_file_mirror_falls_back_to_next_mirror(
        self, tmp_path: Path
    ) -> None:
        missing = (tmp_path / "missing.bin").as_uri()
        second = tmp_path / "second.bin"
        second.write_bytes(b"second")
        target = tmp_path / "f.bin"
        with patch("requests.get") as mock_get:
            url = download_from_mirrors([missing, second.as_uri()], {}, target)
        assert url == second.as_uri()
        assert target.read_bytes() == b"second"
        mock_get.assert_not_called()

    def test_missing_file_mirror_fails_fast(self, tmp_path: Path) -> None:
        """A local file that is not there is a permanent failure: no backoff
        sweep, and the path is named in the error."""
        missing = tmp_path / "missing.bin"
        with (
            patch("esphome.framework_helpers.time.sleep") as mock_sleep,
            pytest.raises(EsphomeError, match="all mirrors") as ei,
        ):
            download_from_mirrors([missing.as_uri()], {}, tmp_path / "f.bin")
        assert f"not a readable file: {missing}" in str(ei.value)
        mock_sleep.assert_not_called()

    def test_directory_file_mirror_is_not_a_file(self, tmp_path: Path) -> None:
        """Pointing at the mirror folder instead of the archive names the
        real problem, not a missing path."""
        with pytest.raises(EsphomeError, match="all mirrors") as ei:
            download_from_mirrors([tmp_path.as_uri()], {}, tmp_path / "f.bin")
        assert f"not a readable file: {tmp_path}" in str(ei.value)

    def test_file_mirror_at_target_is_used_in_place(self, tmp_path: Path) -> None:
        """An archive pre-seeded at the download target itself is not copied
        onto itself; it is accepted where it sits."""
        target = tmp_path / "dist" / "esp-idf-1.2.3.tar.xz"
        target.parent.mkdir()
        target.write_bytes(b"archive")
        url = download_from_mirrors([target.as_uri()], {}, target)
        assert url == target.as_uri()
        assert target.read_bytes() == b"archive"
        assert [p.name for p in (tmp_path / "dist").iterdir()] == [
            "esp-idf-1.2.3.tar.xz"
        ]

    def test_archive_beside_target_survives_fallback(self, tmp_path: Path) -> None:
        """A user's archive stored next to the target under a staging-like
        name is never the staging file: a failed first mirror and a
        succeeding second one leave it untouched."""
        first = tmp_path / "f.bin.copy"
        first.write_bytes(b"first")
        second = tmp_path / "second.bin"
        second.write_bytes(b"second")
        target = tmp_path / "f.bin"
        with patch(
            "esphome.framework_helpers.os.access",
            side_effect=lambda path, mode: Path(path) != first,
        ):
            url = download_from_mirrors([first.as_uri(), second.as_uri()], {}, target)
        assert url == second.as_uri()
        assert target.read_bytes() == b"second"
        assert first.read_bytes() == b"first"
        assert sorted(p.name for p in tmp_path.iterdir()) == [
            "f.bin",
            "f.bin.copy",
            "second.bin",
        ]

    def test_malformed_file_url_falls_back_to_next_mirror(self, tmp_path: Path) -> None:
        """Urlparse rejects the authority; that is a mirror failure, not an
        abort of the whole download."""
        second = tmp_path / "second.bin"
        second.write_bytes(b"second")
        target = tmp_path / "f.bin"
        url = download_from_mirrors(
            ["file://[bad/archive.bin", second.as_uri()], {}, target
        )
        assert url == second.as_uri()
        assert target.read_bytes() == b"second"

    def test_unreadable_in_place_archive_is_a_mirror_failure(
        self, tmp_path: Path
    ) -> None:
        """A pre-seeded archive the process cannot read is refused before it
        is accepted in place, so the next mirror gets its turn."""
        target = tmp_path / "f.bin"
        target.write_bytes(b"archive")
        with (
            patch("esphome.framework_helpers.os.access", return_value=False),
            pytest.raises(EsphomeError, match="all mirrors") as ei,
        ):
            download_from_mirrors([target.as_uri()], {}, target)
        assert f"not a readable file: {target}" in str(ei.value)

    def test_local_copy_rename_retries_sharing_violation(self, tmp_path: Path) -> None:
        """The staged copy is renamed into place with the same retry the
        HTTP download uses, so a transient Windows handle does not fail the
        mirror."""
        source = tmp_path / "local.bin"
        source.write_bytes(b"local")
        target = tmp_path / "f.bin"
        real_replace = Path.replace
        calls: list[int] = []

        def flaky_replace(self: Path, dst: Path) -> Path:
            calls.append(1)
            if len(calls) == 1:
                raise PermissionError("sharing violation")
            return real_replace(self, dst)

        with (
            patch.object(Path, "replace", flaky_replace),
            patch("esphome.framework_helpers.time.sleep") as mock_sleep,
        ):
            url = download_from_mirrors([source.as_uri()], {}, target)
        assert url == source.as_uri()
        assert target.read_bytes() == b"local"
        assert sorted(p.name for p in tmp_path.iterdir()) == ["f.bin", "local.bin"]
        assert len(calls) == 2
        mock_sleep.assert_called_once()

    def test_failed_cleanup_keeps_the_copy_error(
        self, tmp_path: Path, caplog: pytest.LogCaptureFixture
    ) -> None:
        """When removing the staging file fails too, the copy error is the one
        reported and the cleanup failure is only logged."""
        source = tmp_path / "local.bin"
        source.write_bytes(b"local")
        target = tmp_path / "f.bin"
        with (
            patch(
                "esphome.framework_helpers.shutil.copyfile",
                side_effect=OSError("disk full"),
            ),
            patch.object(Path, "unlink", side_effect=OSError("busy")),
            caplog.at_level(logging.DEBUG),
            pytest.raises(EsphomeError, match="all mirrors") as ei,
        ):
            download_from_mirrors([source.as_uri()], {}, target)
        assert "disk full" in str(ei.value)
        assert "busy" not in str(ei.value)
        assert f"Could not remove {tmp_path / 'f.bin.'}" in caplog.text
        assert ".copy: busy" in caplog.text

    def test_failed_copy_leaves_no_partial_target_and_warns(
        self, tmp_path: Path, caplog: pytest.LogCaptureFixture
    ) -> None:
        """A copy that fails midway (disk full, permissions) leaves neither a
        truncated target nor a .part file, warns, and falls to the next
        mirror without a backoff sleep."""
        source = tmp_path / "local.bin"
        source.write_bytes(b"local")
        target = tmp_path / "f.bin"

        def fail_copy(src: object, dst: object) -> None:
            Path(dst).write_bytes(b"lo")
            raise PermissionError("denied")

        with (
            patch("esphome.framework_helpers.shutil.copyfile", side_effect=fail_copy),
            patch("esphome.framework_helpers.time.sleep") as mock_sleep,
            patch("requests.get", return_value=_mock_response(b"second")),
            caplog.at_level(logging.WARNING),
        ):
            url = download_from_mirrors(
                [source.as_uri(), "https://mirror2.com/f"], {}, target
            )
        assert url == "https://mirror2.com/f"
        assert target.read_bytes() == b"second"
        assert sorted(p.name for p in tmp_path.iterdir()) == ["f.bin", "local.bin"]
        assert f"Local mirror {source.as_uri()} is unusable: denied" in caplog.text
        mock_sleep.assert_not_called()

    def test_local_path_from_url(self, tmp_path: Path) -> None:
        """Percent-decoding, an explicit localhost host, and a UNC host; built
        from tmp_path so the paths are absolute on Windows too."""
        target = tmp_path / "a b" / "x.tar.xz"
        assert framework_helpers.local_path_from_url(target.as_uri()) == target
        with_host = target.as_uri().replace("file:///", "file://localhost/", 1)
        assert framework_helpers.local_path_from_url(with_host) == target
        assert framework_helpers.local_path_from_url(
            "file://server/share/x.tar.xz"
        ) == Path("//server/share/x.tar.xz")

    def test_relative_file_url_is_a_mirror_failure(self, tmp_path: Path) -> None:
        """A relative file URL would be read from the current directory;
        it is refused with the reason instead."""
        with pytest.raises(EsphomeError, match="all mirrors") as ei:
            download_from_mirrors(["file:archive.tar.xz"], {}, tmp_path / "f.bin")
        assert "not an absolute path: file:archive.tar.xz" in str(ei.value)


class TestDownloadAndExtract:
    def test_downloads_extracts_and_deletes_archive(self, tmp_path: Path) -> None:
        content = gzip.compress(
            _make_tar([_reg("file.txt")], {"file.txt": b"data"}).getvalue()
        )
        dest = tmp_path / "out"
        with patch("requests.get", return_value=_mock_response(content)):
            url = download_and_extract(
                ["https://example.com/lib.tar.gz"],
                {},
                tmp_path / "lib.archive",
                dest,
            )
        assert url == "https://example.com/lib.tar.gz"
        assert (dest / "file.txt").read_bytes() == b"data"
        # the archive is consumed; only the extraction remains
        assert not (tmp_path / "lib.archive").exists()

    def test_locked_archive_does_not_mask_result(self, tmp_path: Path) -> None:
        """A cleanup unlink blocked by e.g. an AV handle (Windows) must not
        replace the extraction result; the archive simply survives."""
        content = gzip.compress(
            _make_tar([_reg("file.txt")], {"file.txt": b"data"}).getvalue()
        )
        real_unlink = Path.unlink

        def locked_unlink(self: Path, missing_ok: bool = False) -> None:
            if self.name.endswith(".archive"):
                raise PermissionError("held by antivirus")
            real_unlink(self, missing_ok=missing_ok)

        with (
            patch("requests.get", return_value=_mock_response(content)),
            patch("pathlib.Path.unlink", locked_unlink),
        ):
            url = download_and_extract(
                ["https://example.com/lib.tar.gz"],
                {},
                tmp_path / "lib.archive",
                tmp_path / "out",
            )
        assert url == "https://example.com/lib.tar.gz"
        assert (tmp_path / "out" / "file.txt").read_bytes() == b"data"
        assert (tmp_path / "lib.archive").exists()  # left behind, harmless

    def test_corrupt_archive_deleted_on_extract_failure(self, tmp_path: Path) -> None:
        """A complete-but-corrupt archive must not survive to poison the next
        run; without a checksum only a failed extraction can expose it."""
        with (
            patch("requests.get", return_value=_mock_response(b"not an archive")),
            pytest.raises(ValueError, match="Unsupported archive format"),
        ):
            download_and_extract(
                ["https://example.com/lib.tar.gz"],
                {},
                tmp_path / "lib.archive",
                tmp_path / "out",
            )
        assert not (tmp_path / "lib.archive").exists()


def test_importing_framework_helpers_does_not_import_requests() -> None:
    """Importing framework_helpers must not drag in requests.

    requests is a heavy import (~85ms) only needed by download_from_mirrors to
    fetch toolchains during a build. framework_helpers is loaded during config
    validation (esp-idf framework, host platform), so the import is deferred to
    the function that uses it. A fresh interpreter is required because the test
    process has already imported requests.
    """
    result = subprocess.run(
        [
            sys.executable,
            "-c",
            (
                "import sys\nimport esphome.framework_helpers\n"
                "print('\\n'.join(sys.modules))"
            ),
        ],
        capture_output=True,
        text=True,
        check=True,
    )
    assert "requests" not in result.stdout.split()


# ---------------------------------------------------------------------------
# get_python_env_executable_path — Windows branch
# ---------------------------------------------------------------------------


def test_get_python_env_executable_path_nt() -> None:
    """Windows path uses Scripts/ and .exe suffix."""
    from pathlib import PurePosixPath

    with (
        patch.object(os, "name", "nt"),
        patch("esphome.framework_helpers.Path", PurePosixPath),
    ):
        result = get_python_env_executable_path("/env", "python")
    assert str(result) == "/env/Scripts/python.exe"


# ---------------------------------------------------------------------------
# _tar_extract_all — additional branch coverage
# ---------------------------------------------------------------------------


class TestTarExtractAllBranches:
    def test_windows_drive_path_skipped(self, tmp_path: Path) -> None:
        """Windows-style drive path (C:/...) is skipped when os.name == 'nt'."""
        info = tarfile.TarInfo(name="C:/secret.txt")
        info.type = tarfile.REGTYPE
        info.size = 0
        info.mode = 0o644
        buf = io.BytesIO()
        with tarfile.open(fileobj=buf, mode="w") as tf:
            tf.addfile(info)
        buf.seek(0)
        with patch.object(os, "name", "nt"):
            _tar_extract_all(buf, tmp_path)
        assert not list(tmp_path.rglob("*"))

    def test_strip_root_exact_match_skipped(self, tmp_path: Path) -> None:
        """Member whose name equals strip_root exactly (no trailing slash) is skipped."""
        # "wrapper" (file entry) + "wrapper/file.txt" causes _detect_archive_root
        # to return "wrapper"; the bare "wrapper" entry matches strip_root exactly.
        buf = _make_tar(
            [_reg("wrapper"), _reg("wrapper/file.txt")],
            {"wrapper/file.txt": b"content"},
        )
        _tar_extract_all(buf, tmp_path)
        assert not (tmp_path / "wrapper").exists()
        assert (tmp_path / "file.txt").read_bytes() == b"content"

    def test_member_not_under_strip_prefix_skipped(self, tmp_path: Path) -> None:
        """Member whose name doesn't start with strip_prefix is silently skipped."""
        buf = _make_tar([_reg("other/file.txt")], {"other/file.txt": b"data"})
        with patch("esphome.framework_helpers._detect_archive_root", return_value="w"):
            _tar_extract_all(buf, tmp_path)
        assert not list(tmp_path.rglob("*"))

    def test_hardlink_prefix_stripped(self, tmp_path: Path) -> None:
        """Hard-link linkname has wrapper prefix stripped along with its entry name."""
        buf = _make_tar(
            [_reg("wrapper/file.txt"), _hlnk("wrapper/link.txt", "wrapper/file.txt")],
            {"wrapper/file.txt": b"data"},
        )
        _tar_extract_all(buf, tmp_path)
        assert (tmp_path / "file.txt").read_bytes() == b"data"
        assert (tmp_path / "link.txt").exists()

    def test_hardlink_linkname_equals_strip_root_skipped(self, tmp_path: Path) -> None:
        """Hard link whose linkname equals strip_root is silently skipped."""
        buf = _make_tar(
            [_reg("wrapper/file.txt"), _hlnk("wrapper/link.txt", "wrapper")],
            {"wrapper/file.txt": b"data"},
        )
        _tar_extract_all(buf, tmp_path)
        assert not (tmp_path / "link.txt").exists()

    def test_hardlink_linkname_outside_prefix_skipped(self, tmp_path: Path) -> None:
        """Hard link whose linkname doesn't start with strip_prefix is skipped."""
        buf = _make_tar(
            [_reg("wrapper/file.txt"), _hlnk("wrapper/link.txt", "other/file.txt")],
            {"wrapper/file.txt": b"data"},
        )
        _tar_extract_all(buf, tmp_path)
        assert not (tmp_path / "link.txt").exists()

    def test_member_mode_none_skips_sanitization(self, tmp_path: Path) -> None:
        """Member with mode=None bypasses the sanitization block without error."""
        info = _reg("file.txt")
        buf = _make_tar([info], {"file.txt": b"data"})
        buf.seek(0)
        with tarfile.open(fileobj=buf) as tf:
            members = tf.getmembers()
        for m in members:
            m.mode = None
        buf.seek(0)
        with (
            patch("tarfile.TarFile.getmembers", return_value=members),
            patch("tarfile.TarFile.extract"),
        ):
            _tar_extract_all(buf, tmp_path)

    def test_progress_bar_shown(self, tmp_path: Path) -> None:
        """A non-empty progress_header causes ProgressBar to be created and updated."""
        buf = _make_tar([_reg("file.txt")], {"file.txt": b"x"})
        with patch("esphome.framework_helpers.ProgressBar") as mock_pb:
            _tar_extract_all(buf, tmp_path, progress_header="Extracting")
        mock_pb.assert_called_once_with("Extracting")
        mock_pb.return_value.update.assert_called()

    def test_progress_callback_replaces_bar(self, tmp_path: Path) -> None:
        """A progress callback wins over progress_header and ends at 1.0."""
        buf = _make_tar([_reg("a.txt"), _reg("b.txt")], {"a.txt": b"x", "b.txt": b"y"})
        fractions: list[float] = []
        with patch("esphome.framework_helpers.ProgressBar") as mock_pb:
            _tar_extract_all(
                buf, tmp_path, progress_header="Extracting", progress=fractions.append
            )
        mock_pb.assert_not_called()
        assert fractions == sorted(fractions)
        assert fractions[-1] == 1
        assert (tmp_path / "a.txt").is_file()


# ---------------------------------------------------------------------------
# _zip_extract_all — additional branch coverage
# ---------------------------------------------------------------------------


class TestZipExtractAllBranches:
    def test_windows_drive_path_skipped(self, tmp_path: Path) -> None:
        """Windows-style drive path (C:/...) is skipped when os.name == 'nt'."""
        buf = _make_zip([("C:/secret.txt", "bad")])
        with patch.object(os, "name", "nt"):
            _zip_extract_all(buf, tmp_path)
        assert not list(tmp_path.rglob("*"))

    def test_member_not_under_strip_prefix_skipped(self, tmp_path: Path) -> None:
        """Member whose name doesn't start with strip_prefix is silently skipped."""
        buf = _make_zip([("other/file.txt", "data")])
        with patch("esphome.framework_helpers._detect_archive_root", return_value="w"):
            _zip_extract_all(buf, tmp_path)
        assert not list(tmp_path.rglob("*"))

    def test_progress_bar_shown(self, tmp_path: Path) -> None:
        """A non-empty progress_header causes ProgressBar to be created and updated."""
        buf = _make_zip([("file.txt", "hello")])
        with patch("esphome.framework_helpers.ProgressBar") as mock_pb:
            _zip_extract_all(buf, tmp_path, progress_header="Unzipping")
        mock_pb.assert_called_once_with("Unzipping")
        mock_pb.return_value.update.assert_called()

    def test_progress_callback_replaces_bar(self, tmp_path: Path) -> None:
        """A progress callback wins over progress_header and ends at 1.0."""
        buf = _make_zip([("a.txt", "aaa"), ("b.txt", "bbb")])
        fractions: list[float] = []
        with patch("esphome.framework_helpers.ProgressBar") as mock_pb:
            _zip_extract_all(
                buf, tmp_path, progress_header="Unzipping", progress=fractions.append
            )
        mock_pb.assert_not_called()
        assert fractions == sorted(fractions)
        assert fractions[-1] == 1
        assert (tmp_path / "a.txt").is_file()


# ---------------------------------------------------------------------------
# rename_with_retry
# ---------------------------------------------------------------------------


class TestRenameWithRetry:
    def test_success_on_first_attempt(self, tmp_path: Path) -> None:
        src = tmp_path / "src.txt"
        src.write_text("data")
        dst = tmp_path / "dst.txt"
        rename_with_retry(src, dst)
        assert dst.read_text() == "data"
        assert not src.exists()

    def test_retries_on_permission_error_then_succeeds(self, tmp_path: Path) -> None:
        src = tmp_path / "src.txt"
        src.write_text("data")
        dst = tmp_path / "dst.txt"
        call_count = 0
        original_rename = Path.rename

        def flaky_rename(self, target):
            nonlocal call_count
            call_count += 1
            if call_count == 1:
                raise PermissionError("locked")
            return original_rename(self, target)

        with (
            patch.object(Path, "rename", flaky_rename),
            patch("esphome.framework_helpers.time.sleep"),
        ):
            rename_with_retry(src, dst, attempts=3)
        assert dst.read_text() == "data"

    def test_raises_after_all_attempts_fail(self, tmp_path: Path) -> None:
        src = tmp_path / "src.txt"
        src.write_text("data")
        dst = tmp_path / "dst.txt"
        with (
            patch.object(Path, "rename", side_effect=PermissionError("locked")),
            patch("esphome.framework_helpers.time.sleep"),
            pytest.raises(PermissionError),
        ):
            rename_with_retry(src, dst, attempts=3)

    def test_attempts_zero_is_noop(self, tmp_path: Path) -> None:
        """Zero attempts means the for-loop body never runs; src is untouched."""
        src = tmp_path / "src.txt"
        src.write_text("data")
        dst = tmp_path / "dst.txt"
        rename_with_retry(src, dst, attempts=0)
        assert src.exists()
        assert not dst.exists()


# ---------------------------------------------------------------------------
# _7z_extract_all
# ---------------------------------------------------------------------------


@pytest.mark.skipif(not _HAS_PY7ZR, reason="py7zr not installed")
class TestSevenZipExtractAll:
    @staticmethod
    def _make_7z(entries: dict[str, bytes]) -> io.BytesIO:
        import py7zr

        buf = io.BytesIO()
        with py7zr.SevenZipFile(buf, "w") as sz:
            for name, content in entries.items():
                sz.writef(io.BytesIO(content), name)
        buf.seek(0)
        return buf

    def test_basic_extraction_no_wrapper(self, tmp_path: Path) -> None:
        buf = self._make_7z({"a.txt": b"aaa", "b.txt": b"bbb"})
        out = tmp_path / "out"
        out.mkdir()
        _7z_extract_all(buf, out)
        assert (out / "a.txt").exists()
        assert (out / "b.txt").exists()

    def test_strips_wrapper_directory(self, tmp_path: Path) -> None:
        buf = self._make_7z({"wrapper/file.txt": b"data"})
        out = tmp_path / "out"
        out.mkdir()
        _7z_extract_all(buf, out)
        assert (out / "file.txt").exists()
        assert not (out / "wrapper").exists()

    def test_staging_suffix_collision(self, tmp_path: Path) -> None:
        """When .extract_tmp_0 already exists, suffix is incremented to find a free slot."""
        out = tmp_path / "out"
        out.mkdir()
        (out / ".extract_tmp_0").mkdir()
        buf = self._make_7z({"file.txt": b"hi"})
        _7z_extract_all(buf, out)
        assert (out / "file.txt").exists()
        # .extract_tmp_1 should be cleaned up after extraction
        assert not (out / ".extract_tmp_1").exists()

    def test_overwrites_existing_directory(self, tmp_path: Path) -> None:
        """Pre-existing destination directory is replaced."""
        out = tmp_path / "out"
        out.mkdir()
        existing_dir = out / "file.txt"
        existing_dir.mkdir()
        buf = self._make_7z({"file.txt": b"new"})
        _7z_extract_all(buf, out)
        assert (out / "file.txt").is_file()

    def test_overwrites_existing_file(self, tmp_path: Path) -> None:
        """Pre-existing destination file is replaced."""
        out = tmp_path / "out"
        out.mkdir()
        (out / "file.txt").write_bytes(b"old")
        buf = self._make_7z({"file.txt": b"new"})
        _7z_extract_all(buf, out)
        assert (out / "file.txt").exists()

    def test_empty_name_skipped(self, tmp_path: Path) -> None:
        """Archive entries with empty names are silently skipped."""
        import py7zr

        buf = self._make_7z({"file.txt": b"data"})
        out = tmp_path / "out"
        out.mkdir()
        with patch.object(
            py7zr.SevenZipFile, "getnames", return_value=["", "file.txt"]
        ):
            _7z_extract_all(buf, out)
        assert (out / "file.txt").exists()

    def test_path_traversal_skipped(self, tmp_path: Path) -> None:
        """Entries whose resolved path exits extract_dir are skipped."""
        import py7zr

        buf = self._make_7z({"file.txt": b"safe"})
        out = tmp_path / "out"
        out.mkdir()
        with patch.object(
            py7zr.SevenZipFile, "getnames", return_value=["../escape.txt", "file.txt"]
        ):
            _7z_extract_all(buf, out)
        assert not (tmp_path / "escape.txt").exists()
        assert (out / "file.txt").exists()

    def test_progress_bar_shown(self, tmp_path: Path) -> None:
        buf = self._make_7z({"file.txt": b"x"})
        out = tmp_path / "out"
        out.mkdir()
        with patch("esphome.framework_helpers.ProgressBar") as mock_pb:
            _7z_extract_all(buf, out, progress_header="Unpacking 7z")
        mock_pb.assert_called_once_with("Unpacking 7z")
        mock_pb.return_value.update.assert_called()

    def test_progress_callback_replaces_bar(self, tmp_path: Path) -> None:
        """A progress callback wins over progress_header; 7z reports 1.0 once."""
        buf = self._make_7z({"file.txt": b"x"})
        out = tmp_path / "out"
        out.mkdir()
        fractions: list[float] = []
        with patch("esphome.framework_helpers.ProgressBar") as mock_pb:
            _7z_extract_all(
                buf, out, progress_header="Unpacking 7z", progress=fractions.append
            )
        mock_pb.assert_not_called()
        assert fractions == [1]
        assert (out / "file.txt").is_file()

    def test_absolute_path_in_names_skipped(self, tmp_path: Path) -> None:
        """Names that resolve as absolute are silently skipped."""
        import py7zr

        buf = self._make_7z({"file.txt": b"safe"})
        out = tmp_path / "out"
        out.mkdir()

        original_is_absolute = Path.is_absolute

        def patched_is_absolute(self: Path) -> bool:
            if str(self).startswith("C:"):
                return True
            return original_is_absolute(self)

        with (
            patch.object(
                py7zr.SevenZipFile, "getnames", return_value=["C:/evil.txt", "file.txt"]
            ),
            patch.object(Path, "is_absolute", patched_is_absolute),
        ):
            _7z_extract_all(buf, out)
        # Avoid `out / "C:"` here: pathlib treats "C:" as a drive (always
        # "exists" on Windows). Assert on the actual extracted files instead.
        extracted = sorted(p.name for p in out.rglob("*") if p.is_file())
        assert extracted == ["file.txt"]

    def test_dispatched_via_archive_extract_all(self, tmp_path: Path) -> None:
        """archive_extract_all dispatches 7z archives to _7z_extract_all."""
        buf = self._make_7z({"hello.txt": b"world"})
        data = buf.read()
        assert data[:6] == b"\x37\x7a\xbc\xaf\x27\x1c"
        archive = tmp_path / "test.7z"
        archive.write_bytes(data)
        out = tmp_path / "out"
        out.mkdir()
        archive_extract_all(archive, out)
        assert (out / "hello.txt").exists()


# ---------------------------------------------------------------------------
# get_project_compile_flags / get_project_link_flags
# ---------------------------------------------------------------------------


def _make_core(flags: set[str]):
    core = MagicMock()
    core.build_flags = flags
    return core


def test_project_flags_keep_given_order() -> None:
    """A flag list passed in keeps its order; only CORE.build_flags is sorted."""
    flags = ["-Wl,--start-group", "-DB=1", "-Wl,-lfoo", "-DA=1", "-Wl,--end-group"]
    assert get_project_link_flags(flags) == [
        "-Wl,--start-group",
        "-Wl,-lfoo",
        "-Wl,--end-group",
    ]
    assert get_project_compile_flags(flags) == ["-DB=1", "-DA=1"]


class TestGetProjectCompileFlags:
    def test_returns_define_flags(self) -> None:
        with patch("esphome.core.CORE", _make_core({"-DFOO", "-DBAR=1"})):
            assert get_project_compile_flags() == ["-DBAR=1", "-DFOO"]

    def test_returns_warning_flags(self) -> None:
        with patch(
            "esphome.core.CORE",
            _make_core({"-Wno-error", "-Wall"}),
        ):
            assert get_project_compile_flags() == ["-Wall", "-Wno-error"]

    def test_excludes_linker_flags(self) -> None:
        with patch(
            "esphome.core.CORE",
            _make_core({"-DFOO", "-Wl,--gc-sections", "-Wl,-Map=output.map"}),
        ):
            assert get_project_compile_flags() == ["-DFOO"]

    def test_excludes_other_flags(self) -> None:
        with patch(
            "esphome.core.CORE",
            _make_core({"-O2", "-std=gnu++20", "-DFOO"}),
        ):
            assert get_project_compile_flags() == ["-DFOO"]

    def test_empty_build_flags(self) -> None:
        with patch("esphome.core.CORE", _make_core(set())):
            assert get_project_compile_flags() == []

    def test_result_is_sorted(self) -> None:
        with patch(
            "esphome.core.CORE",
            _make_core({"-DZFLAG", "-DAFLAG", "-Wno-unused"}),
        ):
            result = get_project_compile_flags()
            assert result == sorted(result)


class TestGetProjectLinkFlags:
    def test_returns_linker_flags(self) -> None:
        with patch(
            "esphome.core.CORE",
            _make_core({"-Wl,--gc-sections", "-Wl,-Map=output.map"}),
        ):
            assert get_project_link_flags() == [
                "-Wl,--gc-sections",
                "-Wl,-Map=output.map",
            ]

    def test_excludes_compile_flags(self) -> None:
        with patch(
            "esphome.core.CORE",
            _make_core({"-DFOO", "-Wall", "-Wl,--gc-sections"}),
        ):
            assert get_project_link_flags() == ["-Wl,--gc-sections"]

    def test_empty_build_flags(self) -> None:
        with patch("esphome.core.CORE", _make_core(set())):
            assert get_project_link_flags() == []

    def test_result_is_sorted(self) -> None:
        with patch(
            "esphome.core.CORE",
            _make_core({"-Wl,-z", "-Wl,-a", "-Wl,-m"}),
        ):
            result = get_project_link_flags()
            assert result == sorted(result)


def _make_core_cxx(flags: set[str]) -> MagicMock:
    core = MagicMock()
    core.cxx_build_flags = flags
    return core


class TestGetProjectCxxCompileFlags:
    def test_returns_sorted_flags(self) -> None:
        with patch(
            "esphome.core.CORE",
            _make_core_cxx({"-Wno-volatile", "-Wno-deprecated"}),
        ):
            assert get_project_cxx_compile_flags() == [
                "-Wno-deprecated",
                "-Wno-volatile",
            ]

    def test_empty_flags(self) -> None:
        with patch("esphome.core.CORE", _make_core_cxx(set())):
            assert get_project_cxx_compile_flags() == []


def test_resume_fetch_job_threads_tracker(tmp_path: Path) -> None:
    """The batch runner passes the tracker positionally; the shared adapter
    must deliver it as download_with_resume's progress keyword."""
    from esphome.framework_helpers import resume_fetch_job

    with patch("esphome.framework_helpers.download_with_resume") as mock_download:
        fetch = resume_fetch_job("https://x/a.zip", tmp_path / "a", sha256="ff", size=9)
        tracker = lambda done: None  # noqa: E731
        fetch(tracker)
    mock_download.assert_called_once_with(
        "https://x/a.zip", tmp_path / "a", progress=tracker, sha256="ff", size=9
    )


def test_warn_batch_failures_names_each_failure(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """The shared failure loop warns per job with the failure reason."""
    from esphome.framework_helpers import warn_batch_failures

    warn_batch_failures(
        [("toolchain-x@1", OSError("down"))], "Could not prefetch %s: %s"
    )
    assert "Could not prefetch toolchain-x@1: down" in caplog.text
    warn_batch_failures([("lib", OSError("gone"))], "Prefetch of %s failed: %s")
    assert "Prefetch of lib failed: gone" in caplog.text


def test_extract_workers_caps_and_clamps() -> None:
    """Extraction stops scaling well before high core counts, and a batch
    never asks for more workers than it has archives."""
    from esphome.framework_helpers import BATCH_EXTRACT_WORKERS, extract_workers

    with patch("esphome.framework_helpers.get_usable_cpu_count", return_value=64):
        assert extract_workers() == BATCH_EXTRACT_WORKERS
        assert extract_workers(2) == 2
    with patch("esphome.framework_helpers.get_usable_cpu_count", return_value=1):
        assert extract_workers(8) == 1


def test_warn_batch_failures_unexpected_error_keeps_traceback(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """An unexpected error type is not reduced to a bare message; expected
    download failures stay message-only at WARNING."""
    from esphome.framework_helpers import warn_batch_failures

    with caplog.at_level(logging.DEBUG):
        warn_batch_failures(
            [("pkg", TypeError("bad call")), ("lib", OSError("down"))],
            "Could not install %s: %s",
        )
    warnings = {r.getMessage(): r for r in caplog.records if r.levelname == "WARNING"}
    assert warnings["Could not install pkg: bad call"].exc_info is not None
    assert warnings["Could not install lib: down"].exc_info is None
    assert "Failure detail" in caplog.text


@pytest.mark.parametrize(
    ("platform", "input_path", "expected"),
    [
        # win32: drive-letter extended-length prefix is stripped
        (
            "win32",
            "\\\\?\\C:\\Users\\jesse\\AppData\\Local\\ESPHome Builder\\python\\python.exe",
            "C:\\Users\\jesse\\AppData\\Local\\ESPHome Builder\\python\\python.exe",
        ),
        # win32: UNC extended-length prefix is translated to a regular UNC path
        (
            "win32",
            "\\\\?\\UNC\\server\\share\\python.exe",
            "\\\\server\\share\\python.exe",
        ),
        # win32: paths without the prefix are returned unchanged
        (
            "win32",
            "C:\\Users\\jesse\\AppData\\Local\\ESPHome Builder\\python\\python.exe",
            "C:\\Users\\jesse\\AppData\\Local\\ESPHome Builder\\python\\python.exe",
        ),
        # non-win32: prefix is left alone (no-op)
        ("linux", "\\\\?\\C:\\python.exe", "\\\\?\\C:\\python.exe"),
        ("darwin", "/usr/bin/python3", "/usr/bin/python3"),
    ],
)
def test_strip_win_long_path_prefix(
    platform: str, input_path: str, expected: str
) -> None:
    r"""``\\?\`` and ``\\?\UNC\`` prefixes are stripped only on win32."""
    with patch("esphome.framework_helpers.sys.platform", platform):
        assert framework_helpers.strip_win_long_path_prefix(input_path) == expected


def test_discard_partial_download_logs_undeletable(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """An unremovable staging file leaves a debug trace; the caller's
    cache is never pruned, so silence would hide unbounded growth."""
    dest = tmp_path / "archive"
    dest.write_bytes(b"stale")
    with (
        patch.object(Path, "unlink", side_effect=OSError("busy")),
        caplog.at_level(logging.DEBUG),
    ):
        framework_helpers.discard_partial_download(dest)
    assert "Could not remove" in caplog.text


def test_downloaded_bytes_reports_what_is_on_disk(tmp_path: Path) -> None:
    """Part file first, then the landed file, both capped at size; else 0."""
    dest = tmp_path / "archive"
    assert framework_helpers.downloaded_bytes(dest, 4) == 0
    part = tmp_path / "archive.part"
    part.write_bytes(b"ab")
    assert framework_helpers.downloaded_bytes(dest, 4) == 2
    part.write_bytes(b"abcdef")
    assert framework_helpers.downloaded_bytes(dest, 4) == 4
    part.unlink()
    dest.write_bytes(b"abc")
    assert framework_helpers.downloaded_bytes(dest, 4) == 3
    assert framework_helpers.downloaded_bytes(dest) == 3
    dest.write_bytes(b"abcdef")
    assert framework_helpers.downloaded_bytes(dest, 4) == 4


def test_install_lock_holds_a_lock_file_under_root(tmp_path: Path) -> None:
    """The lock file is <root>/<name>.lock, created with its folder, and freed after."""
    from filelock import FileLock, Timeout

    root = tmp_path / "tools"
    other = FileLock(str(root / "sdk-v1.lock"))
    with framework_helpers.install_lock(root, "sdk-v1"):
        assert (root / "sdk-v1.lock").exists()
        with pytest.raises(Timeout):
            other.acquire(timeout=0)
    other.acquire(timeout=0)
    other.release()


def test_install_lock_waits_for_another_build_holding_it(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """A held lock is waited on, never mistaken for a filesystem that cannot
    lock (filelock's Timeout is an OSError as well), and the wait is reported
    once."""
    from filelock import Timeout

    with caplog.at_level(logging.INFO), patch("filelock.FileLock") as file_lock:
        file_lock.return_value.acquire.side_effect = [
            Timeout("sdk.lock"),
            Timeout("sdk.lock"),
            None,
        ]
        with framework_helpers.install_lock(tmp_path, "sdk"):
            pass

    assert file_lock.return_value.acquire.call_count == 3
    file_lock.return_value.release.assert_called_once()
    assert caplog.text.count("Waiting for another build installing sdk") == 1
    assert "continuing without a lock" not in caplog.text


def test_install_lock_runs_unlocked_where_the_filesystem_cannot_lock(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """No soft-lock fallback: its marker outlives a killed build and would hang
    every later one, so the install goes ahead without a lock."""
    with patch("filelock.FileLock") as file_lock:
        file_lock.return_value.acquire.side_effect = OSError(
            errno.ENOSYS, "Function not implemented"
        )
        with framework_helpers.install_lock(tmp_path, "sdk"):
            pass

    assert Path(file_lock.call_args.args[0]) == tmp_path / "sdk.lock"
    assert file_lock.call_args.kwargs == {"fallback_to_soft": False}
    assert "continuing without a lock" in caplog.text
