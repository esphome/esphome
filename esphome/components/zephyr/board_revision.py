"""Parse `board@revision` strings and resolve revisions from `board.yml` the way
Zephyr's `parse_board_components()` and `board_check_revision()` do."""

from dataclasses import dataclass
from pathlib import Path
import re

import yaml

# Zephyr's parse_board_components() pattern
_BOARD_RE = re.compile(
    r"^(?P<name>[^@/]+)(@(?P<revision>[^@/]+))?(?P<qualifiers>/[^@]+)?$"
)

_MAJOR_MINOR_PATCH = "major.minor.patch"
# The revision formats Zephyr's board schema allows
_REVISION_FORMATS = (_MAJOR_MINOR_PATCH, "letter", "number", "custom")
# What Zephyr's board_check_revision() accepts for each format; a short
# major.minor.patch revision is padded with ".0"
_REVISION_PATTERNS: dict[str, re.Pattern[str]] = {
    "letter": re.compile(r"[A-Z]"),
    "number": re.compile(r"[0-9]+"),
    _MAJOR_MINOR_PATCH: re.compile(r"(0|[1-9][0-9]*)(\.[0-9]+)?(\.[0-9]+)?"),
}
# What Zephyr's board schema requires of board.yml's default and revision names
_SCHEMA_PATTERNS: dict[str, re.Pattern[str]] = {
    **_REVISION_PATTERNS,
    _MAJOR_MINOR_PATCH: re.compile(r"(0|[1-9][0-9]*)\.[0-9]+\.[0-9]+"),
}
# The keys Zephyr 4.5.0's board schema allows in a board entry and its revision block
_BOARD_KEYS = frozenset(
    ("name", "full_name", "extend", "vendor", "revision", "socs", "variants")
)
_REVISION_KEYS = frozenset(("format", "default", "exact", "revisions"))
_SOC_KEYS = frozenset(("name", "variants"))


@dataclass(frozen=True)
class BoardParts:
    name: str
    revision: str | None
    qualifiers: str | None  # Includes the leading "/", or None.


def parse_board_string(board: str) -> BoardParts:
    """Split a `<board>[@<revision>][/<qualifiers>]` string into its parts; raise
    ValueError for a string Zephyr rejects."""
    m = _BOARD_RE.match(board)
    if m is None:
        raise ValueError(
            f"Invalid board {board!r}; the format is <board>@<revision>/<qualifiers>"
        )
    return BoardParts(m.group("name"), m.group("revision"), m.group("qualifiers"))


def _revision_key(fmt: str, value: str) -> tuple[int, ...] | str:
    """Return a sort key for a letter or a full major.minor.patch `value`."""
    if fmt == "letter":
        return value
    return tuple(int(p) for p in value.split("."))


def read_board_entries(board_yml: Path) -> list[dict]:
    """Return the board entries of `board_yml`; raise ValueError when it is missing,
    unreadable, or not a `board:` mapping or a `boards:` list of them."""
    try:
        text = board_yml.read_text(encoding="utf-8")
    except FileNotFoundError as err:
        raise ValueError(f"{board_yml} is missing") from err
    except (OSError, UnicodeDecodeError) as err:
        raise ValueError(f"{board_yml}: can't read it: {err}") from err
    try:
        doc = yaml.safe_load(text)
    except yaml.YAMLError as err:
        raise ValueError(f"{board_yml}: not valid YAML: {err}") from err
    if not isinstance(doc, dict):
        raise ValueError(f"{board_yml}: must be a mapping with board: or boards:")
    if "board" in doc and "boards" in doc:
        raise ValueError(f"{board_yml}: has both board: and boards:")
    # As Zephyr's list_boards.py: a "boards:" list or one "board:"
    entries = doc.get("boards", [doc["board"]] if "board" in doc else [])
    if not isinstance(entries, list) or not all(isinstance(e, dict) for e in entries):
        raise ValueError(
            f"{board_yml}: board: must be a mapping, and boards: a list of them"
        )
    return entries


def _read_board_entry(board_dir: Path, board_name: str) -> tuple[dict, str]:
    """Return the entry of `board_name` in `board_dir/board.yml`, and where it is for
    messages; raise ValueError when the file is broken, doesn't declare the board, or
    breaks Zephyr's board schema for it."""
    board_yml = board_dir / "board.yml"
    entries = read_board_entries(board_yml)
    # The last one when a name repeats, as in Zephyr's list_boards.py
    entry = next((e for e in reversed(entries) if e.get("name") == board_name), None)
    if entry is None:
        raise ValueError(f"{board_yml}: doesn't declare board {board_name!r}")
    where = f"{board_yml}: board {board_name!r}"
    if unknown := sorted(map(str, entry.keys() - _BOARD_KEYS)):
        raise ValueError(f"{where} has unknown keys {', '.join(unknown)}")
    if "extend" in entry:
        raise ValueError(f"{where} has both name: and extend:")
    if not isinstance(entry.get("full_name"), str):
        raise ValueError(f"{where} has no text full_name")
    if not isinstance(entry.get("vendor", ""), str):
        raise ValueError(f"{where} has a vendor that isn't text")
    socs = entry.get("socs")
    if not isinstance(socs, list) or not all(
        isinstance(s, dict) and isinstance(s.get("name"), str) and s.keys() <= _SOC_KEYS
        for s in socs
    ):
        raise ValueError(
            f"{where} has no socs list of entries with a text name "
            "(and only name and variants)"
        )
    return entry, where


def board_socs(board_dir: Path, board_name: str) -> list[str]:
    """Return the SoC names `board_name` declares in `board_dir/board.yml`; raise
    ValueError when the file is broken (see `_read_board_entry`)."""
    entry, _ = _read_board_entry(board_dir, board_name)
    return [s["name"] for s in entry["socs"]]


def _read_revision_block(board_dir: Path, board_name: str) -> dict | None:
    """Return the `revision:` block of `board_name` in `board_dir/board.yml`, or None if
    the board has none.

    Raise ValueError when the file is broken (see `_read_board_entry`), or for an empty
    `revisions` list outside `custom`, where Zephyr reads `.conf` file names, which
    ESPHome doesn't.
    """
    entry, where = _read_board_entry(board_dir, board_name)
    if "revision" not in entry:
        return None
    revision = entry["revision"]
    if not isinstance(revision, dict):
        raise ValueError(f"{where} has a revision: that isn't a mapping")
    if unknown := sorted(map(str, revision.keys() - _REVISION_KEYS)):
        raise ValueError(f"{where} has unknown revision keys {', '.join(unknown)}")
    if revision.get("format") not in _REVISION_FORMATS:
        raise ValueError(
            f"{where} has revision format {revision.get('format')!r}; Zephyr "
            "requires one of " + ", ".join(_REVISION_FORMATS)
        )
    if not isinstance(revision.get("default", ""), str):
        raise ValueError(
            f"{where} has a revision default that isn't text (quote it, such as '1.10')"
        )
    if not isinstance(revision.get("exact", False), bool):
        raise ValueError(f"{where} has a revision exact that isn't true or false")
    revisions = revision.get("revisions", [])
    if not isinstance(revisions, list) or not all(
        isinstance(r, dict) and isinstance(r.get("name"), str) for r in revisions
    ):
        raise ValueError(
            f"{where} has revisions that aren't a list of entries with a text "
            "name (quote a name such as '1')"
        )
    fmt = revision["format"]
    if (pattern := _SCHEMA_PATTERNS.get(fmt)) is not None:
        if missing := [k for k in ("default", "revisions") if k not in revision]:
            raise ValueError(
                f"{where} has no revision {' or '.join(missing)}; Zephyr requires "
                "both unless the format is custom"
            )
        if not revisions:
            raise ValueError(
                f"{where} has an empty revisions list; Zephyr then takes the "
                "revisions from its .conf file names, which ESPHome doesn't support"
            )
        names = [r["name"] for r in revisions] + [revision["default"]]
        if bad := [n for n in names if not pattern.fullmatch(n)]:
            raise ValueError(
                f"{where} has a default or revision names {', '.join(map(repr, bad))} "
                f"that don't fit its format {fmt}"
            )
    return revision


def _revision_names(revision: dict) -> list[str]:
    return [r["name"] for r in revision.get("revisions", [])]


def declared_revisions(board_dir: Path, board_name: str) -> list[str] | None:
    """Return the revision names `board_name` declares in `board_dir/board.yml`, or
    None when it has no `revision:` block; raise ValueError when the file is broken
    (see `_read_revision_block`)."""
    revision = _read_revision_block(board_dir, board_name)
    return _revision_names(revision) if revision is not None else None


def _match_revision(revision: dict, requested: str) -> str | None:
    """Return the declared revision Zephyr's `board_check_revision()` picks for
    `requested`, or None when it picks none (see `resolve_revision`)."""
    revisions = _revision_names(revision)
    fmt = revision["format"]
    pattern = _REVISION_PATTERNS.get(fmt)
    if pattern is not None and not pattern.fullmatch(requested):
        return None
    if fmt == _MAJOR_MINOR_PATCH:
        parts = requested.split(".")
        requested = ".".join(parts + ["0"] * (3 - len(parts)))

    if requested in revisions:
        return requested
    # Zephyr picks a lower revision only for letters and versions, never for numbers
    if revision.get("exact", False) or pattern is None or fmt == "number":
        return None

    requested_key = _revision_key(fmt, requested)
    best: str | None = None
    best_key = None
    for candidate in revisions:
        candidate_key = _revision_key(fmt, candidate)
        # >= as Zephyr: the last of equal versions, such as 1.1.0 and 1.01.0, wins
        if candidate_key <= requested_key and (
            best_key is None or candidate_key >= best_key
        ):
            best, best_key = candidate, candidate_key
    return best


def default_revision(board_dir: Path, board_name: str) -> str | None:
    """Return the revision Zephyr builds for `board_name` when none is given, or None
    when there is none or it is "".

    Raise ValueError when `board.yml` is broken, or Zephyr can't match or isn't given
    a default.
    """
    revision = _read_revision_block(board_dir, board_name)
    if revision is None:
        return None
    default = revision.get("default")
    names = ", ".join(f"{board_name}@{n}" for n in _revision_names(revision) if n)
    if revision["format"] != "custom":
        # Zephyr checks the default as it checks a requested revision
        if (resolved := _match_revision(revision, default)) is None:
            raise ValueError(
                f"Board {board_name!r} has default revision {default!r}, which Zephyr "
                "matches to none of its revisions; give the revision in the board "
                f"name, one of {names}"
            )
        return resolved
    if default is None:
        raise ValueError(
            f"Board {board_name!r} gives no default revision, and its revision.cmake "
            "decides what it builds, which ESPHome can't read; give the revision in "
            "the board name"
            + (f", one of {names}" if names else ", as <board>@<revision>")
        )
    # Zephyr 4.5.0's mcb_rx26t and rsk_rx130 revision.cmake ignore their default (a
    # Zephyr bug)
    return default or None


def resolve_revision(
    board_dir: Path, board_name: str, requested: str
) -> tuple[str | None, bool]:
    """Resolve `requested` for `board_name` as Zephyr's `board_check_revision()` does.

    Return `(resolved, declares_revisions)`. `declares_revisions` is False for a
    `custom` format that lists no revision names, which only its `revision.cmake`
    knows. `resolved` is the matched revision, or None when `requested` doesn't fit the
    format, or isn't listed and no lower revision may be picked (`exact: true`, a
    `number` or `custom` format, or none lower declared).

    Raise ValueError when `board.yml` is broken, or the board has no `revision:`, as
    Zephyr then refuses any revision.
    """
    revision = _read_revision_block(board_dir, board_name)
    if revision is None:
        raise ValueError(
            f"Board {board_name!r} does not define any revisions; remove "
            f"@{requested} from the board name"
        )
    if not _revision_names(revision):
        return None, False
    return _match_revision(revision, requested), True
