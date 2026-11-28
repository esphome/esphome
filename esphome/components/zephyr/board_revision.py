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


def _revision_key(fmt: str, value: str) -> tuple[int, int, int] | str:
    """Return a comparable sort key for `value` in Zephyr revision format `fmt`, letter
    or major.minor.patch; raise ValueError when `value` doesn't fit it."""
    if fmt == "letter":
        return value
    # Missing trailing parts are 0, as Zephyr pads them
    parts = [int(p) for p in value.split(".")]
    if len(parts) > 3:
        raise ValueError(f"Too many components in revision {value!r}")
    parts += [0] * (3 - len(parts))
    return (parts[0], parts[1], parts[2])


def _read_revision_block(board_dir: Path, board_name: str) -> dict | None:
    """Return the `revision:` block of `board_name` in `board_dir/board.yml`, or None if
    the file or the block is absent.

    Raise ValueError when the file can't be read or parsed, or breaks one of the
    board schema rules Zephyr has kept since 2024: a known `format`, and `revisions`
    a list of entries with a text `name`.
    """
    board_yml = board_dir / "board.yml"
    try:
        text = board_yml.read_text(encoding="utf-8")
    except FileNotFoundError:
        return None
    except (OSError, UnicodeDecodeError) as err:
        raise ValueError(f"{board_yml}: can't read it: {err}") from err
    try:
        doc = yaml.safe_load(text)
    except yaml.YAMLError as err:
        raise ValueError(f"{board_yml}: not valid YAML: {err}") from err
    if not isinstance(doc, dict):
        raise ValueError(f"{board_yml}: must be a mapping with board: or boards:")
    # As Zephyr's list_boards.py: a "boards:" list or one "board:", picked by name
    entries = doc.get("boards", [doc.get("board")])
    if not isinstance(entries, list):
        return None
    for entry in entries:
        if isinstance(entry, dict) and entry.get("name") == board_name:
            revision = entry.get("revision")
            if not isinstance(revision, dict):
                return None
            if revision.get("format") not in _REVISION_FORMATS:
                raise ValueError(
                    f"{board_yml}: board {board_name!r} has revision format "
                    f"{revision.get('format')!r}; Zephyr requires one of "
                    + ", ".join(_REVISION_FORMATS)
                )
            revisions = revision.get("revisions") or []
            if not isinstance(revisions, list) or not all(
                isinstance(r, dict) and isinstance(r.get("name"), str)
                for r in revisions
            ):
                raise ValueError(
                    f"{board_yml}: board {board_name!r} has revisions that aren't a "
                    "list of entries with a text name (quote a name such as '1')"
                )
            return revision
    return None


def _revision_names(revision: dict) -> list[str]:
    return [r["name"] for r in revision.get("revisions") or []]


def declared_revisions(board_dir: Path, board_name: str) -> list[str]:
    """Return the revision names `board_name` declares in `board_dir/board.yml` (empty
    if none); raise ValueError when the file is broken (see `_read_revision_block`)."""
    revision = _read_revision_block(board_dir, board_name)
    return _revision_names(revision) if revision is not None else []


def default_revision(board_dir: Path, board_name: str) -> str | None:
    """Return `board_name`'s `revision: default:` in `board_dir/board.yml`, which Zephyr
    builds when no `@<revision>` is given; None when there is none, or it is "".

    Raise ValueError for a `custom` format without a default: only the board's own
    `revision.cmake` knows what it builds then, and ESPHome can't run it. Raise it too
    when the file is broken, as `_read_revision_block` says.
    """
    revision = _read_revision_block(board_dir, board_name)
    if revision is None:
        return None
    default = revision.get("default")
    # A custom revision.cmake uses this default too; Zephyr 4.5.0's mcb_rx26t and
    # rsk_rx130 set their list's variable name instead, which is a Zephyr bug
    if default is None and revision["format"] == "custom":
        names = ", ".join(f"{board_name}@{n}" for n in _revision_names(revision) if n)
        raise ValueError(
            f"Board {board_name!r} gives no default revision, and its revision.cmake "
            "decides what it builds, which ESPHome can't read; give the revision in "
            "the board name"
            + (f", one of {names}" if names else ", as <board>@<revision>")
        )
    return str(default) if default not in (None, "") else None


def resolve_revision(
    board_dir: Path, board_name: str, requested: str
) -> tuple[str | None, bool]:
    """Resolve `requested` against `board_name`'s `revision:` block in
    `board_dir/board.yml`.

    Returns `(resolved, declares_revisions)`:
    - `declares_revisions` is False when the board declares no revision names: no
      `revision:` block, or one without a `revisions:` list -- nothing to validate or
      apply an overlay for.
    - When True, `resolved` is the matched revision string, or None when `requested`
      doesn't resolve: it doesn't fit the board's format, or it isn't listed and
      either `exact: true` is set, the format is `number` or one Zephyr leaves to the
      board's own `revision.cmake` (`custom`), or no declared revision is at or below
      it. Like Zephyr's `board_check_revision()`, the closest *lower* revision is
      picked, never a higher one.

    Raise ValueError when the file is broken, as `_read_revision_block` says.
    """
    revision = _read_revision_block(board_dir, board_name)
    revisions = _revision_names(revision) if revision is not None else []
    if not revisions:
        return None, False

    fmt = revision["format"]
    exact = bool(revision.get("exact", False))

    pattern = _REVISION_PATTERNS.get(fmt)
    if pattern is not None and not pattern.fullmatch(requested):
        return None, True
    if fmt == _MAJOR_MINOR_PATCH:
        parts = requested.split(".")
        requested = ".".join(parts + ["0"] * (3 - len(parts)))

    if requested in revisions:
        return requested, True
    # Zephyr picks a lower revision only for letters and versions, never for numbers
    if exact or pattern is None or fmt == "number":
        return None, True

    requested_key = _revision_key(fmt, requested)
    best: str | None = None
    best_key = None
    for candidate in revisions:
        try:
            candidate_key = _revision_key(fmt, candidate)
        except ValueError:
            continue
        if candidate_key <= requested_key and (
            best_key is None or candidate_key > best_key
        ):
            best, best_key = candidate, candidate_key
    return best, True
