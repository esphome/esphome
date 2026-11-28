"""Unit tests for esphome.components.zephyr.board_revision."""

from pathlib import Path

import pytest

from esphome.components.zephyr.board_revision import (
    BoardParts,
    declared_revisions,
    default_revision,
    parse_board_string,
    resolve_revision,
)

# ---------------------------------------------------------------------------
# parse_board_string
# ---------------------------------------------------------------------------


def test_parse_board_string_bare_name() -> None:
    assert parse_board_string("nrf52840dk") == BoardParts("nrf52840dk", None, None)


def test_parse_board_string_with_qualifiers_only() -> None:
    assert parse_board_string("esp32h2_devkitm/esp32h2") == BoardParts(
        "esp32h2_devkitm", None, "/esp32h2"
    )


def test_parse_board_string_letter_revision() -> None:
    assert parse_board_string("some_board@A").revision == "A"


# Up to 4 qualifiers, as in rpi_pico2/rp2350a/m33/w/mcuboot
@pytest.mark.parametrize(
    ("qualifiers", "expected_qualifiers"),
    [
        pytest.param([], None, id="1_segment_no_qualifiers"),
        pytest.param(["soc"], "/soc", id="2_segments_1_qualifier"),
        pytest.param(["soc", "cpu"], "/soc/cpu", id="3_segments_2_qualifiers"),
        pytest.param(
            ["soc", "sense", "uf2"], "/soc/sense/uf2", id="4_segments_3_qualifiers"
        ),
        pytest.param(
            ["soc", "m33", "w", "mcuboot"],
            "/soc/m33/w/mcuboot",
            id="5_segments_4_qualifiers",
        ),
    ],
)
def test_parse_board_string_with_revision_at_each_depth(
    qualifiers: list[str], expected_qualifiers: str | None
) -> None:
    board = "scobc_a1@1.0.0" + "".join(f"/{q}" for q in qualifiers)
    assert parse_board_string(board) == BoardParts(
        "scobc_a1", "1.0.0", expected_qualifiers
    )


# Zephyr keeps a qualifier's extra "/" and the trailing one
@pytest.mark.parametrize(
    ("board", "qualifiers"), [("b//x", "//x"), ("b/soc/", "/soc/")]
)
def test_parse_board_string_keeps_slashes(board: str, qualifiers: str) -> None:
    assert parse_board_string(board) == BoardParts("b", None, qualifiers)


# Each one fails Zephyr's parse_board_components()
@pytest.mark.parametrize(
    "board",
    ["", "@1", "b@", "b@/soc", "b@1@2", "b@1.0.0@", "b/", "b@1/", "b/soc@x"],
)
def test_parse_board_string_rejects_what_zephyr_rejects(board: str) -> None:
    with pytest.raises(ValueError, match="<board>@<revision>/<qualifiers>"):
        parse_board_string(board)


# ---------------------------------------------------------------------------
# board.yml readers
# ---------------------------------------------------------------------------


def _write_board_yml(board_dir: Path, revision_yaml: str) -> Path:
    board_dir.mkdir(parents=True, exist_ok=True)
    (board_dir / "board.yml").write_text(
        "board:\n  name: my_board\n  vendor: acme\n" + revision_yaml
    )
    return board_dir


def _revisions_yaml(fmt: str, *names: str, exact: bool = False) -> str:
    return (
        f"  revision:\n    format: {fmt}\n    exact: {'true' if exact else 'false'}\n"
        "    revisions:\n" + "".join(f"      - name: '{n}'\n" for n in names)
    )


@pytest.mark.parametrize(
    ("revision_yaml", "default"),
    [
        (
            (
                "  revision:\n    format: letter\n    default: B\n    revisions:\n"
                "      - name: A\n      - name: B\n"
            ),
            "B",
        ),
        (_revisions_yaml("number", "1"), None),
        ("", None),
        # stm32_min_dev: its revision.cmake builds the same "blue" without @<revision>
        (
            (
                "  revision:\n    format: custom\n    default: blue\n    revisions:\n"
                "      - name: blue\n      - name: black\n"
            ),
            "blue",
        ),
        # adafruit_qt_py_esp32s3: "" is the board without a revision
        (
            (
                "  revision:\n    format: custom\n    default: ''\n    revisions:\n"
                "      - name: ''\n      - name: psram\n"
            ),
            None,
        ),
    ],
)
def test_default_revision(
    tmp_path: Path, revision_yaml: str, default: str | None
) -> None:
    _write_board_yml(tmp_path, revision_yaml)
    assert default_revision(tmp_path, "my_board") == default


# beagleconnect_freedom gives no default, and its revision.cmake then fails
@pytest.mark.parametrize(
    ("revision_yaml", "message"),
    [
        (
            _revisions_yaml("custom", "C5", "C7"),
            "one of my_board@C5, my_board@C7$",
        ),
        (_revisions_yaml("custom", "", "psram"), "one of my_board@psram$"),
        ("  revision:\n    format: custom\n", "as <board>@<revision>$"),
    ],
)
def test_default_revision_of_a_custom_format(
    tmp_path: Path, revision_yaml: str, message: str
) -> None:
    _write_board_yml(tmp_path, revision_yaml)
    with pytest.raises(ValueError, match=f"revision.cmake.*{message}"):
        default_revision(tmp_path, "my_board")


@pytest.mark.parametrize(
    ("content", "revisions"),
    [
        (
            (
                "board:\n  name: my_board\n  revision:\n    format: number\n"
                "    revisions:\n      - name: '1'\n      - name: '2'\n"
            ),
            ["1", "2"],
        ),
        # The newer schema, a list with one board
        (
            (
                "boards:\n  - name: my_board\n    revision:\n      format: number\n"
                "      revisions:\n        - name: '1'\n"
            ),
            ["1"],
        ),
        ("board:\n  name: my_board\n", []),
        # Several boards in one file: picked by name, as Zephyr does
        (
            (
                "boards:\n  - extend: base\n  - name: other\n"
                "  - name: my_board\n    revision:\n      format: number\n"
                "      revisions:\n        - name: '3'\n"
            ),
            ["3"],
        ),
        ("board:\n  name: other\n  revision:\n    revisions:\n      - name: '1'\n", []),
        # No revisions list, or an empty one: no names, not an error
        ("board:\n  name: my_board\n  revision:\n    format: custom\n", []),
        (
            "board:\n  name: my_board\n  revision:\n    format: number\n    revisions:\n",
            [],
        ),
        # Malformed lists
        ("board:\n  revision:\n    format: number\n    revisions:\n", []),
        ("boards:\n", []),
        ("boards:\n  name: b\n", []),
    ],
)
def test_declared_revisions(tmp_path: Path, content: str, revisions: list[str]) -> None:
    (tmp_path / "board.yml").write_text(content)
    assert declared_revisions(tmp_path, "my_board") == revisions


# Zephyr's board schema takes only these four, written in lower case
@pytest.mark.parametrize(
    ("format_yaml", "shown"),
    [
        ("", "None"),
        ("    format: Letter\n", "'Letter'"),
        ("    format: semver\n", "'semver'"),
        ("    format: 1\n", "1"),
    ],
)
def test_board_yml_with_a_revision_format_zephyr_rejects(
    tmp_path: Path, format_yaml: str, shown: str
) -> None:
    _write_board_yml(
        tmp_path, "  revision:\n" + format_yaml + "    revisions:\n      - name: '1'\n"
    )
    with pytest.raises(ValueError, match=f"board.yml: .* format {shown}; Zephyr"):
        declared_revisions(tmp_path, "my_board")


@pytest.mark.parametrize(
    ("content", "message"),
    [
        (b"board: [\n", "not valid YAML"),
        (b"- not a mapping\n", "must be a mapping"),
        (b"", "must be a mapping"),
        (b"board:\n  name: \xff\n", "can't read it"),
    ],
)
def test_board_yml_that_cant_be_read(
    tmp_path: Path, content: bytes, message: str
) -> None:
    (tmp_path / "board.yml").write_bytes(content)
    with pytest.raises(ValueError, match=f"board.yml: {message}"):
        declared_revisions(tmp_path, "my_board")


def test_board_yml_that_is_a_folder(tmp_path: Path) -> None:
    (tmp_path / "board.yml").mkdir()
    with pytest.raises(ValueError, match="board.yml: can't read it"):
        default_revision(tmp_path, "my_board")


# Zephyr's board schema has wanted a list of entries with a text name since 2024
@pytest.mark.parametrize(
    "revisions_yaml",
    [
        "    revisions:\n      name: '1'\n",
        "    revisions:\n      - '1'\n",
        "    revisions:\n      - default: '1'\n",
        "    revisions:\n      - name: 1\n",
    ],
)
def test_board_yml_with_broken_revisions(tmp_path: Path, revisions_yaml: str) -> None:
    _write_board_yml(tmp_path, "  revision:\n    format: number\n" + revisions_yaml)
    with pytest.raises(ValueError, match="board.yml: .* text name"):
        resolve_revision(tmp_path, "my_board", "1")


# ---------------------------------------------------------------------------
# resolve_revision
# ---------------------------------------------------------------------------


@pytest.mark.parametrize(
    "revision_yaml",
    [
        pytest.param(None, id="no_board_yml"),
        pytest.param("", id="no_revision_block"),
        pytest.param("  revision:\n    format: number\n", id="no_revisions_list"),
    ],
)
def test_resolve_revision_on_a_board_without_revisions(
    tmp_path: Path, revision_yaml: str | None
) -> None:
    if revision_yaml is not None:
        _write_board_yml(tmp_path, revision_yaml)
    assert resolve_revision(tmp_path, "my_board", "1") == (None, False)


@pytest.mark.parametrize(
    ("requested", "resolved"),
    [
        ("2", "2"),
        ("0", None),
        ("3", None),  # Zephyr never picks a lower number
        ("02", None),
        ("x", None),
    ],
)
def test_resolve_revision_number_format(
    tmp_path: Path, requested: str, resolved: str | None
) -> None:
    board_dir = _write_board_yml(tmp_path, _revisions_yaml("number", "1", "2"))
    assert resolve_revision(board_dir, "my_board", requested) == (resolved, True)


# actinius_icarus declares 1.4.0 and 2.0.0
@pytest.mark.parametrize(
    ("exact", "requested", "resolved"),
    [
        (False, "2.0.0", "2.0.0"),
        (False, "1.9.0", "1.4.0"),  # the closest lower one
        (False, "2", "2.0.0"),  # padded with ".0", as Zephyr does
        (False, "2.1", "2.0.0"),
        (False, "1.0.0", None),  # below every declared one
        (True, "1.4.0", "1.4.0"),
        (True, "2", "2.0.0"),
        (True, "2.0", "2.0.0"),
        (True, "1.9.0", None),
    ],
)
def test_resolve_revision_major_minor_patch(
    tmp_path: Path, exact: bool, requested: str, resolved: str | None
) -> None:
    board_dir = _write_board_yml(
        tmp_path, _revisions_yaml("major.minor.patch", "1.4.0", "2.0.0", exact=exact)
    )
    assert resolve_revision(board_dir, "my_board", requested) == (resolved, True)


@pytest.mark.parametrize(
    ("requested", "resolved"),
    [
        ("B", "A"),  # the closest lower one
        ("b", None),  # Zephyr takes only A to Z
    ],
)
def test_resolve_revision_letter_format(
    tmp_path: Path, requested: str, resolved: str | None
) -> None:
    board_dir = _write_board_yml(tmp_path, _revisions_yaml("letter", "A", "C"))
    assert resolve_revision(board_dir, "my_board", requested) == (resolved, True)


# The board's own revision.cmake handles a custom format, so only a listed name matches
@pytest.mark.parametrize(
    ("requested", "resolved"),
    [("rev_a", "rev_a"), ("1.0", "1.0"), ("1.5", None), ("rev_b", None)],
)
def test_resolve_revision_custom_format(
    tmp_path: Path, requested: str, resolved: str | None
) -> None:
    board_dir = _write_board_yml(tmp_path, _revisions_yaml("custom", "1.0", "rev_a"))
    assert resolve_revision(board_dir, "my_board", requested) == (resolved, True)


@pytest.mark.parametrize("requested", ["not-a-version", "1.2.3.4", "01.0.0"])
def test_resolve_revision_rejects_a_malformed_requested_value(
    tmp_path: Path, requested: str
) -> None:
    board_dir = _write_board_yml(
        tmp_path, _revisions_yaml("major.minor.patch", "1.4.0", "2.0.0")
    )
    assert resolve_revision(board_dir, "my_board", requested) == (None, True)


@pytest.mark.parametrize("malformed", ["beta", "1.2.3.4"])
def test_resolve_revision_skips_a_malformed_declared_revision(
    tmp_path: Path, malformed: str
) -> None:
    board_dir = _write_board_yml(
        tmp_path, _revisions_yaml("major.minor.patch", malformed, "1.0.0")
    )
    assert resolve_revision(board_dir, "my_board", "1.5.0") == ("1.0.0", True)
