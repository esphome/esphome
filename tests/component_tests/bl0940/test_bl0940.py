"""Tests for the bl0940 sensor defaults."""

import pytest

from esphome.components.bl0940.sensor import (
    CONF_LEGACY_MODE,
    CONF_READ_COMMAND,
    CONF_WRITE_COMMAND,
    set_command_defaults,
)


@pytest.mark.parametrize(
    ("legacy_mode", "read_command", "write_command"),
    [
        # BL0940 datasheet V1.1 sections 3.2.3 and 3.2.4: read 0x58, write 0xA8
        pytest.param(False, 0x58, 0xA8, id="datasheet"),
        pytest.param(True, 0x50, 0xA0, id="legacy"),
    ],
)
def test_command_defaults(
    legacy_mode: bool, read_command: int, write_command: int
) -> None:
    config = set_command_defaults({CONF_LEGACY_MODE: legacy_mode})
    assert config[CONF_READ_COMMAND] == read_command
    assert config[CONF_WRITE_COMMAND] == write_command
