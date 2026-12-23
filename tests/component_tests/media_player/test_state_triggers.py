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
    for key, state in (
        ("on_idle", "IDLE"),
        ("on_play", "PLAYING"),
        ("on_pause", "PAUSED"),
        ("on_announcement", "ANNOUNCING"),
        ("on_turn_on", "ON"),
        ("on_turn_off", "OFF"),
    ):
        assert f"static bool player_{key}_0_last;" in body
        assert (
            f"if (esphome::internal::change_trigger::entered(player_{key}_0_last, "
            f"(::player->state == media_player::MEDIA_PLAYER_STATE_{state})))"
        ) in body
