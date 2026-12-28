"""Tests for the bl0940 sensor defaults."""

from esphome.components.bl0940.sensor import (
    CONF_LEGACY_MODE,
    CONF_READ_COMMAND,
    CONF_WRITE_COMMAND,
    set_command_defaults,
)


def test_datasheet_commands_without_legacy_mode() -> None:
    # BL0940 datasheet V1.1 sections 3.2.3 and 3.2.4: read 0x58, write 0xA8
    config = set_command_defaults({CONF_LEGACY_MODE: False})
    assert config[CONF_READ_COMMAND] == 0x58
    assert config[CONF_WRITE_COMMAND] == 0xA8


def test_legacy_commands() -> None:
    config = set_command_defaults({CONF_LEGACY_MODE: True})
    assert config[CONF_READ_COMMAND] == 0x50
    assert config[CONF_WRITE_COMMAND] == 0xA0
