"""Read a board's devicetree from the installed Zephyr workspace."""

from pathlib import Path

from esphome.core import CORE

from .board_revision import board_socs, parse_board_string, read_board_entries
from .const import KEY_BOARD_DIR_CACHE, KEY_ZEPHYR


def _find_board_dir(zephyr_base: Path, board: str) -> Path | None:
    """`board`'s folder: the one whose board.yml declares it, found as Zephyr's
    list_boards.py does; None when none does. Raise ValueError when several do, when
    another board.yml extends it, which ESPHome doesn't read, or when a board.yml that
    may declare it can't be read."""
    name = parse_board_string(board).name
    cache = CORE.data[KEY_ZEPHYR][KEY_BOARD_DIR_CACHE]
    if name in cache:
        return Path(cache[name]) if cache[name] else None

    found = []
    extensions = []
    for board_yml in sorted((zephyr_base / "boards").rglob("board.yml")):
        # Only a file naming the board can declare it, so the others aren't parsed
        try:
            if name not in board_yml.read_text(encoding="utf-8"):
                continue
        except (OSError, UnicodeDecodeError) as err:
            raise ValueError(f"{board_yml}: can't read it: {err}") from err
        entries = read_board_entries(board_yml)
        if any(e.get("name") == name for e in entries):
            found.append(board_yml.parent)
        if any(e.get("extend") == name for e in entries):
            extensions.append(board_yml)
    if len(found) > 1:
        raise ValueError(
            f"Board {name!r} is declared in several folders, which Zephyr refuses: "
            + ", ".join(map(str, found))
        )
    # Zephyr skips an extension of a board it doesn't have
    if found and extensions:
        raise ValueError(
            f"Board {name!r} has additions in {', '.join(map(str, extensions))} "
            f"(extend: {name}), which ESPHome doesn't read"
        )

    result = found[0] if found else None
    cache[name] = str(result) if result is not None else ""
    return result


def _board_qualifiers(board: str, socs: list[str]) -> str | None:
    """`board`'s qualifiers as Zephyr's boards.cmake completes them: the SoC of a
    single-SoC board fills in when they are left out or start with "/"."""
    parts = parse_board_string(board)
    name = parts.name
    # parse_board_string keeps the leading "/"
    qualifiers = parts.qualifiers[1:] if parts.qualifiers else None
    # boards.cmake neither completes nor checks the qualifiers of a board with no SoC
    if not socs:
        return qualifiers
    if len(socs) == 1:
        if qualifiers is None:
            return socs[0]
        if qualifiers.startswith("/"):
            return socs[0] + qualifiers
    if qualifiers is None or qualifiers.startswith("/"):
        raise ValueError(
            f"Board {name!r} has several SoCs ({', '.join(socs)}); give one, "
            f"such as {name}/{socs[0]}"
        )
    return qualifiers


def _find_qualified_file(
    board_dir: Path, board: str, suffix: str, revision: str | None = None
) -> Path | None:
    """`board`'s file ending in `suffix`, with `revision` last in its name, by Zephyr's
    two names: with every qualifier, or without the SoC. Raise ValueError where
    Zephyr stops the build: both exist, or the short one on a board without one SoC.
    Whether the board has this target is not checked here.
    """
    name = parse_board_string(board).name
    socs = board_socs(board_dir, name)
    qualifiers = _board_qualifiers(board, socs)
    segments = qualifiers.split("/") if qualifiers else []
    tail = [revision.replace(".", "_")] if revision else []
    full = board_dir / ("_".join([name, *segments, *tail]) + suffix)
    # Zephyr's zephyr_build_string() makes the short name only with qualifiers
    if not segments:
        return full if full.exists() else None
    short = board_dir / ("_".join([name, *segments[1:], *tail]) + suffix)
    if short.exists() and len(socs) != 1:
        raise ValueError(
            f"Board {name!r} isn't a single-SoC board, so Zephyr refuses {short.name}; "
            "its name needs the SoC"
        )
    if full.exists() and short.exists():
        raise ValueError(
            f"Board {name!r} has both {full.name} and {short.name}, which Zephyr refuses"
        )
    if full.exists():
        return full
    return short if short.exists() else None


def _find_revision_overlay(
    board_dir: Path, board: str, resolved_revision: str | None
) -> Path | None:
    """The overlay of `board` at `resolved_revision`, if there is one; Zephyr takes
    none without a revision in its name."""
    if not resolved_revision:
        return None
    return _find_qualified_file(board_dir, board, ".overlay", resolved_revision)


def _find_dts_file(board_dir: Path, board: str) -> Path | None:
    """`board`'s .dts file, or None, where Zephyr builds an empty devicetree."""
    return _find_qualified_file(board_dir, board, ".dts")
