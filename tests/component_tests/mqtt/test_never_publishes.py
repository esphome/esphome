"""mqtt.never_publishes() is true only for an empty custom state or command topic."""

import pytest

from esphome.components import mqtt
from esphome.const import CONF_COMMAND_TOPIC, CONF_INTERNAL, CONF_STATE_TOPIC
from esphome.types import ConfigType


@pytest.mark.parametrize(
    ("config", "expected"),
    [
        ({}, False),
        # The internal flag can change before the MQTT component sets up
        ({CONF_INTERNAL: True}, False),
        ({CONF_INTERNAL: True, CONF_STATE_TOPIC: "a/b"}, False),
        ({CONF_STATE_TOPIC: ""}, True),
        ({CONF_COMMAND_TOPIC: ""}, True),
        ({CONF_INTERNAL: True, CONF_COMMAND_TOPIC: "a/b"}, False),
    ],
)
def test_never_publishes(config: ConfigType, expected: bool) -> None:
    assert mqtt.never_publishes(config) is expected
