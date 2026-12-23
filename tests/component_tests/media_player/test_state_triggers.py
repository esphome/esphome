"""Tests for the media player state triggers."""

from collections.abc import Callable
from pathlib import Path

from tests.component_tests.helpers import static_function_body


def test_state_triggers_run_on_entering_their_state(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("state_triggers.yaml"))

    assert (
        main_cpp.count(
            "player->add_on_state_callback(esphome__player__on_state_callback);"
        )
        == 1
    )
    assert (
        "static void esphome__player__on_state_callback(media_player::MediaPlayerState state)"
        in main_cpp
    )
    body = static_function_body(main_cpp, "esphome__player__on_state_callback")
    # One previous state for all six, stored before any automation runs, which are called without the argument
    assert body.count("static media_player::MediaPlayerState ") == 1
    assert body.index("player_last = player_now;") < body.index("__fn();")
    assert "__fn(state)" not in body
    for state in ("IDLE", "PLAYING", "PAUSED", "ANNOUNCING", "ON", "OFF"):
        value = f"media_player::MEDIA_PLAYER_STATE_{state}"
        assert (
            f"if (((player_last == player_now) && ((player_now == {value}) && (player_was != {value}))))"
            in body
        )
