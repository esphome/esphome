"""Tests for finding a board's devicetree files in the Zephyr workspace."""

from pathlib import Path
import re
import shutil

import pytest

from esphome.components.zephyr.const import KEY_BOARD_DIR_CACHE, KEY_ZEPHYR
from esphome.components.zephyr.dts_lookup import (
    _find_board_dir,
    _find_dts_file,
    _find_revision_overlay,
)
from esphome.core import CORE


@pytest.fixture(autouse=True)
def zephyr_data() -> None:
    """The cache as set_variant_core_data leaves it."""
    CORE.data[KEY_ZEPHYR] = {KEY_BOARD_DIR_CACHE: {}}


def _board(
    folder: Path,
    name: str = "my_board",
    socs: tuple[str, ...] = ("my_soc",),
    files: tuple[str, ...] = (),
) -> Path:
    """A board folder with its board.yml and empty `files`."""
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "board.yml").write_text(
        f"board:\n  name: {name}\n  full_name: My Board\n  socs:"
        + ("".join(f"\n    - name: {s}" for s in socs) if socs else " []")
        + "\n"
    )
    for file in files:
        (folder / file).touch()
    return folder


# ---------------------------------------------------------------------------
# _find_board_dir
# ---------------------------------------------------------------------------


@pytest.mark.parametrize(
    "board", ["my_board", "my_board@1.0.0", "my_board/my_soc/cpuapp", "my_board//cpu"]
)
def test_find_board_dir_by_the_board_yml_name(tmp_path: Path, board: str) -> None:
    # Zephyr goes by board.yml alone: snps/nsim's board is in nsim/arc_classic, and
    # shields/frdm_kw41z is a shield, not the board
    (tmp_path / "boards" / "acme" / "my_board").mkdir(parents=True)
    (tmp_path / "boards" / "shields" / "my_board").mkdir(parents=True)
    folder = _board(tmp_path / "boards" / "acme" / "my_board" / "classic")
    _board(tmp_path / "boards" / "acme" / "other", "other")
    assert _find_board_dir(tmp_path, board) == folder


def test_find_board_dir_in_a_boards_list(tmp_path: Path) -> None:
    folder = tmp_path / "boards" / "acme" / "family"
    folder.mkdir(parents=True)
    (folder / "board.yml").write_text(
        "boards:\n  - extend: other\n  - name: other\n  - name: my_board\n"
    )
    assert _find_board_dir(tmp_path, "my_board") == folder


@pytest.mark.parametrize("with_boards", [True, False])
def test_find_board_dir_of_an_unknown_board(tmp_path: Path, with_boards: bool) -> None:
    if with_boards:
        _board(tmp_path / "boards" / "acme" / "other", "other")
        # Only an extension: it declares no board
        (tmp_path / "boards" / "acme" / "ext").mkdir()
        (tmp_path / "boards" / "acme" / "ext" / "board.yml").write_text(
            "board:\n  extend: my_board\n"
        )
    assert _find_board_dir(tmp_path, "my_board") is None


@pytest.mark.parametrize("found", [True, False])
def test_find_board_dir_scans_once_per_board(tmp_path: Path, found: bool) -> None:
    if found:
        _board(tmp_path / "boards" / "acme" / "my_board")
    first = _find_board_dir(tmp_path, "my_board")
    shutil.rmtree(tmp_path / "boards", ignore_errors=True)
    assert _find_board_dir(tmp_path, "my_board@2/my_soc") == first


def test_find_board_dir_declared_twice(tmp_path: Path) -> None:
    _board(tmp_path / "boards" / "acme" / "my_board")
    _board(tmp_path / "boards" / "other" / "my_board")
    with pytest.raises(ValueError, match="'my_board' is declared in several folders"):
        _find_board_dir(tmp_path, "my_board")
    # Not cached, so a fixed tree is read again
    shutil.rmtree(tmp_path / "boards" / "other")
    assert _find_board_dir(tmp_path, "my_board") == tmp_path / "boards" / "acme" / (
        "my_board"
    )


@pytest.mark.parametrize(
    ("where", "content"),
    [
        ("acme/ext", "board:\n  extend: my_board\n"),
        # In the board's own file too
        (
            "acme/my_board",
            (
                "boards:\n  - name: my_board\n    full_name: My Board\n"
                "    socs:\n      - name: my_soc\n  - extend: my_board\n"
            ),
        ),
    ],
)
def test_find_board_dir_of_an_extended_board(
    tmp_path: Path, where: str, content: str
) -> None:
    """Refused, as ESPHome doesn't read the extension's files."""
    _board(tmp_path / "boards" / "acme" / "my_board")
    board_yml = tmp_path / "boards" / where / "board.yml"
    board_yml.parent.mkdir(parents=True, exist_ok=True)
    board_yml.write_text(content)
    with pytest.raises(
        ValueError,
        match=f"^Board 'my_board' has additions in {re.escape(str(board_yml))} "
        r"\(extend: my_board\), which ESPHome doesn't read$",
    ):
        _find_board_dir(tmp_path, "my_board")
    assert CORE.data[KEY_ZEPHYR][KEY_BOARD_DIR_CACHE] == {}


@pytest.mark.parametrize(
    ("content", "message"),
    [
        (b"board: [my_board\n", "not valid YAML"),
        (b"board:\n  name: my_board \xff\n", "can't read it"),
        (b"board: my_board\n", "board: must be a mapping"),
    ],
)
def test_find_board_dir_with_a_broken_board_yml_naming_it(
    tmp_path: Path, content: bytes, message: str
) -> None:
    folder = tmp_path / "boards" / "acme" / "broken"
    folder.mkdir(parents=True)
    (folder / "board.yml").write_bytes(content)
    with pytest.raises(ValueError, match=f"board.yml: {message}"):
        _find_board_dir(tmp_path, "my_board")


def test_find_board_dir_skips_a_broken_board_yml_of_another_board(
    tmp_path: Path,
) -> None:
    (tmp_path / "boards" / "acme" / "broken").mkdir(parents=True)
    (tmp_path / "boards" / "acme" / "broken" / "board.yml").write_text("board: [\n")
    folder = _board(tmp_path / "boards" / "acme" / "my_board")
    assert _find_board_dir(tmp_path, "my_board") == folder


# ---------------------------------------------------------------------------
# _find_dts_file and _find_revision_overlay
# ---------------------------------------------------------------------------


@pytest.mark.parametrize(
    ("socs", "files", "board", "found"),
    [
        # A single SoC fills in when the qualifiers are left out or start with "/"
        (("my_soc",), ("my_board_my_soc.dts",), "my_board", "my_board_my_soc.dts"),
        (("my_soc",), ("my_board.dts",), "my_board", "my_board.dts"),
        (("my_soc",), ("my_board.dts",), "my_board@1.0.0", "my_board.dts"),
        (
            ("my_soc",),
            ("my_board_my_soc_cpuapp.dts", "my_board_my_soc_cpunet.dts"),
            "my_board//cpuapp",
            "my_board_my_soc_cpuapp.dts",
        ),
        (
            ("my_soc",),
            ("my_board.dts", "my_board_cpunet.dts"),
            "my_board/my_soc/cpunet",
            "my_board_cpunet.dts",
        ),
        (
            ("soc_a", "soc_b"),
            ("my_board_soc_a.dts", "my_board_soc_b.dts"),
            "my_board/soc_b",
            "my_board_soc_b.dts",
        ),
        # Zephyr builds an empty devicetree then, so another core's tree isn't taken
        (("my_soc",), ("my_board_my_soc_m4.dts",), "my_board/my_soc/a7", None),
        (("my_soc",), ("other.dts",), "my_board", None),
        # The schema allows no SoC; Zephyr then takes the qualifiers as they are
        ((), ("my_board.dts",), "my_board", "my_board.dts"),
        ((), ("my_board_cpu.dts",), "my_board/cpu", "my_board_cpu.dts"),
    ],
)
def test_find_dts_file(
    tmp_path: Path,
    socs: tuple[str, ...],
    files: tuple[str, ...],
    board: str,
    found: str | None,
) -> None:
    folder = _board(tmp_path, "my_board", socs, files)
    assert _find_dts_file(folder, board) == (folder / found if found else None)


@pytest.mark.parametrize(
    ("socs", "files", "board", "message"),
    [
        (
            ("my_soc",),
            ("my_board_my_soc.dts", "my_board.dts"),
            "my_board",
            "has both my_board_my_soc.dts and my_board.dts",
        ),
        (
            ("soc_a", "soc_b"),
            ("my_board_soc_a.dts", "my_board.dts"),
            "my_board/soc_a",
            "isn't a single-SoC board, so Zephyr refuses my_board.dts",
        ),
        (
            (),
            ("my_board_cpu.dts", "my_board.dts"),
            "my_board/cpu",
            "isn't a single-SoC board, so Zephyr refuses my_board.dts",
        ),
        (("soc_a", "soc_b"), (), "my_board", r"has several SoCs \(soc_a, soc_b\)"),
        (
            ("soc_a", "soc_b"),
            (),
            "my_board//cpu",
            "has several SoCs.* such as my_board/soc_a$",
        ),
    ],
)
def test_find_dts_file_where_zephyr_stops(
    tmp_path: Path,
    socs: tuple[str, ...],
    files: tuple[str, ...],
    board: str,
    message: str,
) -> None:
    folder = _board(tmp_path, "my_board", socs, files)
    with pytest.raises(ValueError, match=f"Board 'my_board' {message}"):
        _find_dts_file(folder, board)


@pytest.mark.parametrize(
    ("files", "board", "revision", "found"),
    [
        (("my_board_1_0_0.overlay",), "my_board", "1.0.0", "my_board_1_0_0.overlay"),
        (
            ("my_board_my_soc_B.overlay",),
            "my_board@B/my_soc",
            "B",
            "my_board_my_soc_B.overlay",
        ),
        (
            ("my_board_my_soc_cpuapp_2.overlay", "my_board_cpunet_2.overlay"),
            "my_board//cpuapp",
            "2",
            "my_board_my_soc_cpuapp_2.overlay",
        ),
        # Zephyr takes only overlays with the revision in their name
        (("my_board.overlay", "my_board_my_soc.overlay"), "my_board", "1.0.0", None),
        (("my_board_1_0_0.overlay",), "my_board", "2.0.0", None),
        (("my_board.overlay",), "my_board", "", None),
        (("my_board.overlay",), "my_board", None, None),
    ],
)
def test_find_revision_overlay(
    tmp_path: Path,
    files: tuple[str, ...],
    board: str,
    revision: str | None,
    found: str | None,
) -> None:
    folder = _board(tmp_path, "my_board", files=files)
    assert _find_revision_overlay(folder, board, revision) == (
        folder / found if found else None
    )


def test_find_revision_overlay_with_both_names(tmp_path: Path) -> None:
    folder = _board(tmp_path, files=("my_board_1.overlay", "my_board_my_soc_1.overlay"))
    with pytest.raises(
        ValueError, match="both my_board_my_soc_1.overlay and my_board_1"
    ):
        _find_revision_overlay(folder, "my_board", "1")


def test_find_dts_file_with_a_broken_board_yml(tmp_path: Path) -> None:
    (tmp_path / "board.yml").write_text("board:\n  name: my_board\n")
    with pytest.raises(ValueError, match="has no text full_name"):
        _find_dts_file(tmp_path, "my_board")
