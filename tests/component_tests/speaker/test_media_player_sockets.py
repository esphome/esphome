"""Tests for the speaker media player's socket reservations."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.socket import KEY_SOCKET_CONSUMERS_TCP
from esphome.core import CORE


@pytest.mark.parametrize(
    ("config_file", "readers"),
    [
        ("socket_budget_announcement_only.yaml", 1),
        ("socket_budget.yaml", 2),
    ],
)
def test_reserves_one_socket_per_pipeline(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    readers: int,
) -> None:
    """Each playback pipeline reserves one socket."""
    generate_main(component_config_path(config_file))

    assert CORE.data[KEY_SOCKET_CONSUMERS_TCP]["speaker_media_player"] == readers
