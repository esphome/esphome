"""Tests for the media player state triggers."""

from collections.abc import Callable
from pathlib import Path
import re

from tests.component_tests.helpers import static_function_body

_STATE_ACTIONS = (
    ("IDLE", "idle"),
    ("PLAYING", "play"),
    ("PAUSED", "pause"),
    ("ANNOUNCING", "announcement"),
    ("ON", "turn on"),
    ("OFF", "turn off"),
)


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
    body = static_function_body(main_cpp, "esphome__player__on_state_callback")
    # One previous state for all six, read from the player, not the callback's argument, and stored first
    assert body.startswith(
        "  static media_player::MediaPlayerState player_last;\n"
        "  media_player::MediaPlayerState player_was = player_last;\n"
        "  media_player::MediaPlayerState player_now = ::player->state;\n"
        "  player_last = player_now;\n"
    )
    # (condition or "", automation function) in run order
    calls = re.findall(r"^  (?:if \((.*)\)\n    )?(\w+)\(\);$", body, re.MULTILINE)
    # on_state first, on every publish
    on_state = calls[0]
    assert on_state[0] == ""
    assert 'ESP_LOGD("main", "state")' in static_function_body(main_cpp, on_state[1])
    assert len(calls) == 1 + len(_STATE_ACTIONS)
    for (condition, function), (state, text) in zip(
        calls[1:], _STATE_ACTIONS, strict=True
    ):
        value = f"media_player::MEDIA_PLAYER_STATE_{state}"
        assert condition == (
            f"((player_last == player_now) && ((player_now == {value}) && (player_was != {value})))"
        )
        assert f'ESP_LOGD("main", "{text}")' in static_function_body(main_cpp, function)
