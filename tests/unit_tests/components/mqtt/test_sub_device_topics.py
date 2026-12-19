"""Tests for the MQTT check that entities do not share topics or discovery ids."""

from __future__ import annotations

from collections.abc import Generator
import logging
import re

import pytest

from esphome.components import mqtt
from esphome.config import Config
import esphome.config_validation as cv
from esphome.const import (
    CONF_COMMAND_TOPIC,
    CONF_DEVICE_ID,
    CONF_DEVICES,
    CONF_DISCOVERY,
    CONF_ESPHOME,
    CONF_ID,
    CONF_INTERNAL,
    CONF_MQTT_ID,
    CONF_NAME,
    CONF_STATE_TOPIC,
    CONF_TOPIC_PREFIX,
)
from esphome.core import CORE, ID
from esphome.cpp_generator import MockObjClass
import esphome.final_validate as fv

DEVICES = {"living_room": "Living Room", "bedroom": "Bedroom"}
MQTT_CLASSES: dict[str, MockObjClass] = {
    "sensor": mqtt.MQTTSensorComponent,
    "binary_sensor": mqtt.MQTTBinarySensorComponent,
    "text_sensor": mqtt.MQTTTextSensor,
    "switch": mqtt.MQTTSwitchComponent,
    "cover": mqtt.MQTTCoverComponent,
    "button": mqtt.MQTTButtonComponent,
}


@pytest.fixture(autouse=True)
def full_config() -> Generator[Config]:
    config = Config()
    config[CONF_ESPHOME] = {CONF_DEVICES: []}
    token = fv.full_config.set(config)
    for device_id, name in DEVICES.items():
        _add_device(device_id, name)
    yield config
    fv.full_config.reset(token)


def _add_device(device_id: str, name: str) -> None:
    devices = fv.full_config.get()[CONF_ESPHOME][CONF_DEVICES]
    devices.append({CONF_ID: ID(device_id), CONF_NAME: name})


def _add(
    device_id: str, platform: str, name: str, mqtt: bool = True, **mqtt_options
) -> None:
    entities = fv.full_config.get().setdefault(platform, [])
    entity_id = ID(f"{platform}_{len(entities)}")
    entity = {CONF_ID: entity_id, CONF_NAME: name, **mqtt_options}
    if device_id:
        entity[CONF_DEVICE_ID] = ID(device_id)
    # Set by cv.OnlyWith(CONF_MQTT_ID, "mqtt") on platforms with an MQTT component
    if mqtt:
        entity[CONF_MQTT_ID] = ID(f"{entity_id.id}_mqtt", type=MQTT_CLASSES[platform])
    entities.append(entity)


def _config(
    sub_device_topics: bool = False, topic_prefix: str = "node", discovery: bool = True
) -> dict:
    return {
        mqtt.CONF_SUB_DEVICE_TOPICS: sub_device_topics,
        CONF_TOPIC_PREFIX: topic_prefix,
        CONF_DISCOVERY: discovery,
    }


# An entity: sub-device id ("" for the main device), platform, name, options
Entity = tuple[str, str, str, dict]

_CUSTOM_SWITCH = {CONF_STATE_TOPIC: "own/heater", CONF_COMMAND_TOPIC: "own/heater/set"}


def _add_all(entities: list[Entity]) -> None:
    for device_id, platform, name, options in entities:
        _add(device_id, platform, name, **options)


@pytest.mark.parametrize(
    ("entities", "expected"),
    [
        pytest.param(
            [
                ("living_room", "sensor", "Temperature", {}),
                ("bedroom", "sensor", "Temperature", {}),
                ("", "sensor", "Temperature", {}),
                ("living_room", "sensor", "Humidity", {}),
                # Another component type: other topics
                ("living_room", "binary_sensor", "Temperature", {}),
            ],
            [
                (
                    "state topic and discovery id",
                    [
                        "sensor 'Temperature' on the main device",
                        "sensor 'Temperature' on device 'bedroom'",
                        "sensor 'Temperature' on device 'living_room'",
                    ],
                    False,
                )
            ],
            id="equal_names_on_sub_devices",
        ),
        pytest.param(
            [
                # A text sensor publishes as an MQTT sensor; a binary sensor does not
                ("living_room", "text_sensor", "Status", {}),
                ("living_room", "sensor", "Status", {}),
                ("", "binary_sensor", "Status", {}),
            ],
            [
                (
                    "state topic and discovery id",
                    [
                        "sensor 'Status' on device 'living_room'",
                        "sensor 'Status' on device 'living_room'",
                    ],
                    True,
                )
            ],
            id="text_sensor_keyed_as_sensor",
        ),
        pytest.param(
            [
                # Buttons publish no state, and their own command topics share nothing
                ("living_room", "button", "Restart", {CONF_COMMAND_TOPIC: "own/a"}),
                ("bedroom", "button", "Restart", {CONF_COMMAND_TOPIC: "own/b"}),
            ],
            [
                (
                    "discovery id",
                    [
                        "button 'Restart' on device 'bedroom'",
                        "button 'Restart' on device 'living_room'",
                    ],
                    False,
                )
            ],
            id="buttons_publish_no_state",
        ),
    ],
)
def test_shared_mqtt_ids(entities: list[Entity], expected: list) -> None:
    _add_all(entities)
    assert mqtt._shared_mqtt_ids(_config()) == expected


_TWO_SENSORS = [
    ("living_room", "sensor", "Temperature", {}),
    ("bedroom", "sensor", "Temperature", {}),
]


@pytest.mark.parametrize(
    ("entities", "config", "warning"),
    [
        pytest.param(
            _TWO_SENSORS,
            _config(),
            "share their state topic and discovery id",
            id="shared_topics_warn",
        ),
        pytest.param(
            [
                ("living_room", "sensor", "Temperature", {CONF_STATE_TOPIC: "a/t"}),
                ("bedroom", "sensor", "Temperature", {CONF_STATE_TOPIC: "b/t"}),
            ],
            _config(topic_prefix=""),
            "share their discovery id,",
            id="custom_topics_still_share_a_discovery_id",
        ),
        pytest.param(
            _TWO_SENSORS,
            _config(discovery=False),
            "share their state topic,",
            id="discovery_off",
        ),
        pytest.param(
            [
                ("living_room", "switch", "Heater", {CONF_STATE_TOPIC: "a/heater"}),
                ("bedroom", "switch", "Heater", {CONF_STATE_TOPIC: "b/heater"}),
            ],
            _config(discovery=False),
            "share their command topic,",
            id="custom_state_topics_share_a_command_topic",
        ),
        pytest.param(
            [
                ("living_room", "sensor", "Temperature", {}),
                ("bedroom", "sensor", "Humidity", {}),
            ],
            _config(),
            None,
            id="different_names",
        ),
        pytest.param(
            [*_TWO_SENSORS, ("", "sensor", "Temperature", {})],
            _config(sub_device_topics=True),
            None,
            id="sub_device_topics_keep_equal_names_apart",
        ),
        pytest.param(
            [
                ("living_room", "switch", "Heater", _CUSTOM_SWITCH),
                ("bedroom", "switch", "Heater", _CUSTOM_SWITCH),
            ],
            _config(discovery=False),
            None,
            id="custom_state_and_command_topics",
        ),
        pytest.param(
            [
                ("living_room", "switch", "Heater", {CONF_STATE_TOPIC: "a/heater"}),
                ("bedroom", "switch", "Heater", {CONF_COMMAND_TOPIC: "b/heater/set"}),
            ],
            _config(discovery=False),
            None,
            id="disjoint_default_topics",
        ),
        pytest.param(
            [
                ("", "sensor", "Датчик открытия", {CONF_STATE_TOPIC: "a/t"}),
                ("", "sensor", "Датчик закрытия", {CONF_STATE_TOPIC: "b/t"}),
            ],
            _config(discovery=False),
            None,
            id="custom_state_topics_on_one_device",
        ),
        pytest.param(
            [
                ("bedroom", "sensor", "Temperature", {}),
                ("", "sensor", "Bedroom Temperature", {CONF_INTERNAL: True}),
            ],
            _config(sub_device_topics=True),
            None,
            id="internal",
        ),
        *(
            pytest.param(
                [
                    ("living_room", "sensor", "Temperature", options),
                    ("bedroom", "sensor", "Temperature", options),
                ],
                config,
                None,
                id=test_id,
            )
            for test_id, options, config in (
                # No default topics: not on MQTT at all
                ("no_topic_prefix", {}, _config(topic_prefix="")),
                ("empty_state_topic", {CONF_STATE_TOPIC: ""}, _config()),
                ("discovery_off", {CONF_STATE_TOPIC: "t"}, _config(discovery=False)),
                (
                    "entity_discovery_off",
                    {CONF_STATE_TOPIC: "t", CONF_DISCOVERY: False},
                    _config(),
                ),
            )
        ),
    ],
)
def test_warnings(
    entities: list[Entity],
    config: dict,
    warning: str | None,
    caplog: pytest.LogCaptureFixture,
) -> None:
    _add_all(entities)
    with caplog.at_level(logging.WARNING):
        mqtt._final_validate(config)
    if warning is None:
        assert caplog.text == ""
    else:
        assert warning in caplog.text
        assert "sub_device_topics: true" in caplog.text


@pytest.mark.parametrize(
    ("devices", "entities", "config", "match"),
    [
        pytest.param(
            {},
            [
                ("bedroom", "sensor", "Temperature", {}),
                ("", "sensor", "Bedroom Temperature", {}),
            ],
            _config(sub_device_topics=True),
            # The default topics still differ
            "share their discovery id$",
            id="sub_device_and_entity_name_meet_a_main_device_name",
        ),
        pytest.param(
            {"battery_1": "Battery A", "battery_2": "Battery_A"},
            [
                ("battery_1", "sensor", "Voltage", {}),
                ("battery_2", "sensor", "Voltage", {}),
            ],
            _config(sub_device_topics=True),
            "share their state topic and discovery id",
            id="sub_device_names_sanitize_alike",
        ),
        pytest.param(
            {"battery_1": "Battery A", "battery_2": "Battery_A"},
            [
                ("battery_1", "cover", "Heater", _CUSTOM_SWITCH),
                ("battery_2", "cover", "Heater", _CUSTOM_SWITCH),
            ],
            _config(sub_device_topics=True, discovery=False),
            # position/command and the other sub-topics stay default topics
            "share their default topics",
            id="sub_topics_despite_custom_topics",
        ),
        pytest.param(
            {},
            [
                ("", "sensor", "Датчик открытия", {}),
                ("", "sensor", "Датчик закрытия", {}),
            ],
            _config(),
            "mqtt builds default topics and discovery topics from the entity object_id",
            id="names_sanitize_alike_on_one_device",
        ),
        pytest.param(
            {},
            [
                ("", "switch", "Датчик открытия", {CONF_STATE_TOPIC: "a/s"}),
                ("", "switch", "Датчик закрытия", {CONF_STATE_TOPIC: "b/s"}),
            ],
            _config(discovery=False),
            "share their command topic",
            id="shared_command_topic_on_one_device",
        ),
        pytest.param(
            {},
            [
                ("living_room", "text_sensor", "Status", {}),
                ("living_room", "sensor", "Status", {}),
            ],
            _config(),
            "share their state topic and discovery id",
            id="text_sensor_and_sensor_on_one_device",
        ),
    ],
)
def test_errors(
    devices: dict[str, str], entities: list[Entity], config: dict, match: str
) -> None:
    for device_id, name in devices.items():
        _add_device(device_id, name)
    _add_all(entities)
    with pytest.raises(cv.Invalid, match=re.compile(match, re.MULTILINE)):
        mqtt._final_validate(config)


def test_platforms_without_an_mqtt_component_are_left_out(
    caplog: pytest.LogCaptureFixture,
) -> None:
    _add("living_room", "media_player", "Speaker", mqtt=False)
    _add("bedroom", "media_player", "Speaker", mqtt=False)
    _add("", "media_player", "Bedroom Speaker", mqtt=False)
    with caplog.at_level(logging.WARNING):
        mqtt._final_validate(_config())
        mqtt._final_validate(_config(sub_device_topics=True))
    assert caplog.text == ""


def test_skipped_in_testing_mode(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(CORE, "testing_mode", True)
    _add("", "sensor", "Датчик открытия")
    _add("", "sensor", "Датчик закрытия")
    assert mqtt._final_validate(_config()) is not None
