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
    # One static for all six, stored before any automation runs
    assert body.count("static media_player::MediaPlayerState ") == 1
    assert "media_player::MediaPlayerState player_was = player_last;" in body
    assert "player_last = ::player->state;" in body
    assert body.index("player_last = ::player->state;") < body.index("__fn(state);")
    for state in ("IDLE", "PLAYING", "PAUSED", "ANNOUNCING", "ON", "OFF"):
        value = f"media_player::MEDIA_PLAYER_STATE_{state}"
        assert f"if (::player->state == {value} && player_was != {value})" in body
