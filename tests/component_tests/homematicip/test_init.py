"""Tests for the configuration of the homematicip component."""

from collections.abc import Callable
import contextlib
from pathlib import Path
import re
from types import ModuleType
from typing import Any

import pytest

from esphome import config_validation as cv
from esphome.automation import ACTION_REGISTRY
from esphome.components import homematicip
from esphome.components.homematicip import (
    binary_sensor,
    button,
    climate,
    cover,
    event,
    light,
    number,
    select,
    sensor,
    switch,
    valve,
)
from esphome.components.tcp.packet_interface import TcpPacketInterface
from esphome.config import Config
from esphome.core import CORE, ID, Lambda
import esphome.final_validate as fv
from esphome.types import ConfigType

KEY = "7E1C93A05BD2468F0E39C7614DB8F225"
MODEL = "bosch-light-control"
SHUTTER_MODEL = "bosch-shutter-control"
PLUG = "bosch-smart-plug"
CONTACT = "bosch-door-window-contact"
THERMOSTAT = "bosch-thermostat-230v"
VALVES = "hmip-falmot-c8"
THERMOSTAT_SETTINGS = {"heating_type": "radiator", "valve_type": "normally_open"}
CODE = "XX01SG3014F711A000000000000001DLK00112233445566778899AABBCCDDEEFF"
LINK = {"id": ID("link"), "max_packet_size": 61}
HUB = {"id": ID("hub"), "packet_interface": ID("link"), "devices": [{"number": 1}]}

SetFullConfig = Callable[..., None]


@pytest.fixture
def set_full_config() -> SetFullConfig:
    """Sets the configuration that final validation sees; the autouse fixture restores it."""

    def setter(
        full_config: dict[str, Any],
        declare_ids: list[tuple[ID, list[str | int]]] | None = None,
    ) -> None:
        config = Config()
        config.update(full_config)
        config.declare_ids.extend(declare_ids or [])
        fv.full_config.set(config)

    return setter


@pytest.fixture
def test_main(generate_main: Callable[[str | Path], str], tmp_path: Path) -> str:
    """The generated code for the build test configuration."""
    components = Path(__file__).parents[2] / "components"
    config = tmp_path / "test.yaml"
    config.write_text(
        "esphome:\n  name: test\nesp8266:\n  board: d1_mini\npackages:\n"
        f"  homematicip: !include {components.as_posix()}/homematicip/test.esp8266-ard.yaml\n"
    )
    return generate_main(config)


def _set_device(set_full_config: SetFullConfig, model: str) -> None:
    device = ID("device", is_declaration=True, type=homematicip.Device)
    set_full_config(
        {"homematicip": {"devices": [{"id": device, "model": model}]}},
        [(device, ["homematicip", "devices", 0, "id"])],
    )


def _pair(number: int | Lambda) -> ConfigType:
    return {"homematicip.pair": {"id": ID("hub"), "number": number, "code": CODE}}


def _unpair(number: int | Lambda) -> ConfigType:
    return {"homematicip.unpair": {"id": ID("hub"), "number": number}}


@pytest.mark.parametrize(
    ("numbers", "match"),
    [
        ([1, 1], "of its own"),
        ([0], "at least 1"),
        ([256], "at most 255"),
        ([], "at least 1"),
    ],
)
def test_wrong_numbers_are_refused(numbers: list[int], match: str) -> None:
    devices = [{"number": number, "model": MODEL} for number in numbers]
    with pytest.raises(cv.Invalid, match=match):
        homematicip.CONFIG_SCHEMA({"network_key": KEY, "devices": devices})


@pytest.mark.parametrize(
    ("device", "match"),
    [
        ({"number": 1}, "model not specified"),
        ({"number": 1, "model": "HmIP-BROLL"}, "Unknown value"),
    ],
)
def test_the_model_is_required_and_known(device: ConfigType, match: str) -> None:
    with pytest.raises(cv.Invalid, match=match):
        homematicip.CONFIG_SCHEMA({"network_key": KEY, "devices": [device]})


@pytest.mark.parametrize(
    ("model", "settings", "match"),
    [
        (THERMOSTAT, {"heating_type": "radiator"}, "valve_type"),
        (THERMOSTAT, {"valve_type": "normally_open"}, "heating_type"),
        (THERMOSTAT, {**THERMOSTAT_SETTINGS, "valve_type": "open"}, "Unknown value"),
        (MODEL, THERMOSTAT_SETTINGS, "extra keys not allowed"),
    ],
)
def test_only_a_thermostat_needs_its_settings(
    model: str, settings: ConfigType, match: str
) -> None:
    devices = [{"number": 1, "model": model, **settings}]
    with pytest.raises(cv.Invalid, match=match):
        homematicip.CONFIG_SCHEMA({"network_key": KEY, "devices": devices})


@pytest.mark.parametrize(
    ("device", "match"),
    [
        ({"model": "custom", "channel": 16}, "at most 15"),
        ({"model": "custom", "channel": -1}, "at least 0"),
        # The message is only valid until the trigger returns
        ({"model": "custom", "on_message": [{"delay": "1s"}]}, "on_message"),
        ({"model": MODEL, "channel": 3}, "extra keys not allowed"),
        ({"model": MODEL, "on_message": []}, "extra keys not allowed"),
    ],
)
def test_wrong_options_of_a_custom_device_are_refused(
    device: ConfigType, match: str
) -> None:
    with pytest.raises(cv.Invalid, match=match):
        homematicip.CONFIG_SCHEMA(
            {"network_key": KEY, "devices": [{"number": 1, **device}]}
        )


@pytest.mark.parametrize(
    ("model", "slat_time", "match"),
    [
        (MODEL, "2s", "extra keys not allowed"),
        # The two highest bits of the value are its unit
        (SHUTTER_MODEL, "61s", "at most 60s"),
    ],
)
def test_the_slats_need_a_shutter_control_and_not_too_long(
    model: str, slat_time: str, match: str
) -> None:
    devices = [{"number": 1, "model": model, "slat_time": slat_time}]
    with pytest.raises(cv.Invalid, match=match):
        homematicip.CONFIG_SCHEMA({"network_key": KEY, "devices": devices})


def test_a_shutter_has_no_slats_by_default() -> None:
    devices = [{"number": 1, "model": SHUTTER_MODEL}]
    config = homematicip.CONFIG_SCHEMA({"network_key": KEY, "devices": devices})
    assert config["devices"][0]["slat_time"].total_milliseconds == 0


def test_the_models_fit_the_device() -> None:
    """The C++ side keeps the type in 16 bits and has one bit for each of 16 channels."""
    for _, type_, channel, _ in homematicip.MODELS.values():
        assert 0 <= type_ <= 0xFFFF
        assert 0 <= channel < 16 - sensor.METER_CHANNEL


def test_a_plain_link_is_accepted(set_full_config: SetFullConfig) -> None:
    set_full_config({"packet_interface": [LINK]})
    homematicip.FINAL_VALIDATE_SCHEMA(HUB)


@pytest.mark.parametrize(
    ("link", "match"),
    [
        ({**LINK, "max_packet_size": 60}, "at least 61"),
        ({**LINK, "addressing": {}}, "no layers"),
        ({**LINK, "reliability": {}}, "no layers"),
        # A link that brings its own layers
        ({**LINK, "id": ID("link", type=TcpPacketInterface)}, "no layers"),
        # The id of a peer
        (
            {"id": ID("radio"), "addressing": {"peers": [{"id": ID("link")}]}},
            "no layers",
        ),
        # A link that has peers
        ({**LINK, "addressing": {"peers": [{"id": ID("peer")}]}}, "use the id of one"),
    ],
)
def test_the_packet_interface_must_pass_plain_packets(
    set_full_config: SetFullConfig, link: ConfigType, match: str
) -> None:
    set_full_config({"packet_interface": [link]})
    with pytest.raises(cv.Invalid, match=match):
        homematicip.FINAL_VALIDATE_SCHEMA(HUB)


@pytest.mark.parametrize("action", [_pair, _unpair])
@pytest.mark.parametrize("number", [1, Lambda("return 3;")])
def test_pairing_a_configured_device_is_accepted(
    set_full_config: SetFullConfig,
    action: Callable[[int | Lambda], ConfigType],
    number: int | Lambda,
) -> None:
    set_full_config(
        {
            "packet_interface": [LINK],
            "homematicip": HUB,
            "button": [{"on_press": {"then": [action(number)]}}],
        }
    )
    homematicip.FINAL_VALIDATE_SCHEMA(HUB)


@pytest.mark.parametrize("action", [_pair, _unpair])
def test_pairing_a_device_that_is_not_configured_is_refused(
    set_full_config: SetFullConfig, action: Callable[[int | Lambda], ConfigType]
) -> None:
    set_full_config(
        {
            "packet_interface": [LINK],
            "homematicip": HUB,
            "button": [{"on_press": {"then": [action(2)]}}],
        }
    )
    with pytest.raises(cv.Invalid, match="Device 2 is not in the 'devices'"):
        homematicip.FINAL_VALIDATE_SCHEMA(HUB)


@pytest.mark.parametrize(
    "code",
    [
        CODE,
        CODE.replace("F711A", "f711a"),  # Hexadecimal digits in either case
        f"{CODE} and more",  # Only the start is read
        Lambda('return "XX";'),  # Checked when the action runs
    ],
)
def test_a_pairing_code_is_accepted(code: str | Lambda) -> None:
    assert homematicip.PAIR_SCHEMA({"id": ID("hub"), "number": 1, "code": code})


@pytest.mark.parametrize(
    "code",
    [
        CODE[:-1],  # Too short
        CODE.replace("SG", "SX"),
        CODE.replace("DLK", "DLX"),
        CODE.replace("DLK00", "DLK0G"),  # Not hexadecimal
        "3014F711A000000000000001",  # Only the number of the device
    ],
)
def test_a_wrong_pairing_code_is_refused(code: str) -> None:
    with pytest.raises(cv.Invalid, match="QR code"):
        homematicip.PAIR_SCHEMA({"id": ID("hub"), "number": 1, "code": code})


_CONTACT = "needs a door/window contact, but '{}' is a {}"
_RELAY = "needs a relay, but '{}' is a {}"
_THERMOSTAT = "needs a thermostat, but '{}' is a {}"
_VALVES_NOT_RELAY = _RELAY.format(VALVES, "valve actuator")
_CONTACT_NOT_RELAY = _RELAY.format(CONTACT, "door/window contact")
_SHUTTER = "needs a shutter, but '{}' is a {}"


@pytest.mark.parametrize(
    ("platform", "entity", "model", "match"),
    [
        (cover, {}, MODEL, _SHUTTER.format(MODEL, "relay")),
        (
            switch,
            {"type": "relay"},
            SHUTTER_MODEL,
            _RELAY.format(SHUTTER_MODEL, "shutter"),
        ),
        (light, {}, SHUTTER_MODEL, _RELAY.format(SHUTTER_MODEL, "shutter")),
        (climate, {}, MODEL, _THERMOSTAT.format(MODEL, "relay")),
        (
            number,
            {"temperature_offset": {}},
            SHUTTER_MODEL,
            _THERMOSTAT.format(SHUTTER_MODEL, "shutter"),
        ),
        (
            number,
            {"running_time_down": {}},
            THERMOSTAT,
            _SHUTTER.format(THERMOSTAT, "thermostat"),
        ),
        (
            number,
            {"running_time_up": {}},
            THERMOSTAT,
            _SHUTTER.format(THERMOSTAT, "thermostat"),
        ),
        (select, {}, MODEL, _THERMOSTAT.format(MODEL, "relay")),
        (switch, {"type": "child_lock"}, MODEL, _THERMOSTAT.format(MODEL, "relay")),
        (switch, {"type": "child_lock"}, PLUG, _THERMOSTAT.format(PLUG, "relay")),
        (
            switch,
            {"type": "turn_on_after_power_failure"},
            MODEL,
            f"needs a '{PLUG}', but the device is a '{MODEL}'",
        ),
        (light, {}, THERMOSTAT, _RELAY.format(THERMOSTAT, "thermostat")),
        (
            switch,
            {"type": "relay"},
            THERMOSTAT,
            _RELAY.format(THERMOSTAT, "thermostat"),
        ),
        (light, {}, VALVES, _VALVES_NOT_RELAY),
        (switch, {"type": "relay"}, VALVES, _VALVES_NOT_RELAY),
        (sensor, {"power": {}}, VALVES, _VALVES_NOT_RELAY),
        (sensor, {"energy": {}}, THERMOSTAT, _RELAY.format(THERMOSTAT, "thermostat")),
        (cover, {}, VALVES, f"needs a shutter, but '{VALVES}' is a valve actuator"),
        (climate, {}, VALVES, _THERMOSTAT.format(VALVES, "valve actuator")),
        (valve, {}, MODEL, f"needs a valve actuator, but '{MODEL}' is a relay"),
        (binary_sensor, {"opening": {}}, MODEL, _CONTACT.format(MODEL, "relay")),
        (binary_sensor, {"low_battery": {}}, PLUG, _CONTACT.format(PLUG, "relay")),
        (sensor, {"battery_voltage": {}}, MODEL, _CONTACT.format(MODEL, "relay")),
        (light, {}, CONTACT, _CONTACT_NOT_RELAY),
        (sensor, {"voltage": {}}, CONTACT, _CONTACT_NOT_RELAY),
    ],
)
def test_an_entity_needs_a_device_of_its_kind(
    set_full_config: SetFullConfig,
    platform: ModuleType,
    entity: ConfigType,
    model: str,
    match: str,
) -> None:
    _set_device(set_full_config, model)
    with pytest.raises(cv.Invalid, match=match) as error:
        platform.FINAL_VALIDATE_SCHEMA(
            {**entity, "homematicip_device_id": ID("device")}
        )
    assert error.value.path == ["homematicip_device_id"]


@pytest.mark.parametrize(
    ("model", "entity"),
    [(VALVES, {"signal_strength": {}}), (MODEL, {"signal_strength": {}, "power": {}})],
)
def test_every_device_has_a_signal_and_a_relay_also_a_meter(
    set_full_config: SetFullConfig, model: str, entity: ConfigType
) -> None:
    device = ID("device", is_declaration=True, type=homematicip.Device)
    set_full_config(
        {"homematicip": {"devices": [{"id": device, "model": model}]}},
        [(device, ["homematicip", "devices", 0, "id"])],
    )
    sensor.FINAL_VALIDATE_SCHEMA({**entity, "homematicip_device_id": ID("device")})


@pytest.mark.parametrize(
    ("platform", "entity", "model"),
    [
        (switch, {"type": "relay"}, PLUG),
        (switch, {"type": "turn_on_after_power_failure"}, PLUG),
        (light, {}, PLUG),
        (event, {"channel": 2}, MODEL),
        (event, {"channel": 2}, SHUTTER_MODEL),
        (binary_sensor, {"opening": {}, "low_battery": {}}, CONTACT),
        (binary_sensor, {"connected": {}}, CONTACT),
        (binary_sensor, {"connected": {}}, MODEL),
        (sensor, {"battery_voltage": {}, "signal_strength": {}}, CONTACT),
        (sensor, {"signal_strength": {}}, MODEL),
    ],
)
def test_an_entity_fits_its_device(
    set_full_config: SetFullConfig,
    platform: ModuleType,
    entity: ConfigType,
    model: str,
) -> None:
    _set_device(set_full_config, model)
    platform.FINAL_VALIDATE_SCHEMA({**entity, "homematicip_device_id": ID("device")})


def test_a_calibration_needs_a_cover_for_the_same_device(
    set_full_config: SetFullConfig,
) -> None:
    entry = {"platform": "homematicip", "homematicip_device_id": ID("shutter")}
    set_full_config({"cover": [entry]})
    button.FINAL_VALIDATE_SCHEMA({"homematicip_device_id": ID("shutter")})
    with pytest.raises(cv.Invalid, match="needs a cover") as error:
        button.FINAL_VALIDATE_SCHEMA({"homematicip_device_id": ID("other_shutter")})
    assert error.value.path == ["homematicip_device_id"]


def test_a_shutter_is_shown_as_one_and_its_button_among_the_settings() -> None:
    config = cover.CONFIG_SCHEMA({"homematicip_device_id": "device", "name": "Shutter"})
    assert config["device_class"] == "shutter"
    config = button.CONFIG_SCHEMA(
        {"homematicip_device_id": "device", "calibrate": {"name": "Calibrate"}}
    )
    assert str(config["calibrate"]["entity_category"]) == "config"


@pytest.mark.parametrize(
    ("option", "match"),
    [
        ({"effects": [{"strobe": {}}]}, "airtime"),
        ({"restore_mode": "ALWAYS_ON"}, "keeps its state"),
        ({"restore_state": "all"}, "keeps its state"),
        ({"initial_state": {"state": True}}, "keeps its state"),
    ],
)
def test_an_option_that_a_light_cannot_use_is_refused(
    option: ConfigType, match: str
) -> None:
    config = {"name": "Office light", "homematicip_device_id": ID("device")}
    light.CONFIG_SCHEMA(config)
    with pytest.raises(cv.Invalid, match=match):
        light.CONFIG_SCHEMA({**config, **option})


def test_a_time_within_the_limits_is_accepted() -> None:
    schema = ACTION_REGISTRY[homematicip.TURN_ON_FOR_ACTION].schema
    assert (
        schema({"id": "light", "duration": "1s"})["duration"].total_milliseconds == 1000
    )


@pytest.mark.parametrize(
    ("duration", "match"), [("999ms", "at least 1s"), ("86401s", "at most 24h")]
)
def test_a_time_beyond_the_limits_is_refused(duration: str, match: str) -> None:
    schema = ACTION_REGISTRY[homematicip.TURN_ON_FOR_ACTION].schema
    with pytest.raises(cv.Invalid, match=match):
        schema({"id": "light", "duration": duration})


@pytest.mark.parametrize("message", ["86090201c8", "06FF03", "C60002010000000000"])
def test_a_command_from_the_log_is_accepted(message: str) -> None:
    schema = ACTION_REGISTRY[homematicip.SEND_MESSAGE_ACTION].schema
    assert schema({"id": "custom", "message": message})["message"] == message


@pytest.mark.parametrize(
    "message",
    [
        # Without quotes
        8609020100,
        "",
        "8609",
        "86090201c",
        "86090201000000000000",
        "86090201xx",
        "86 09 02 01 c8",
        # A setting and a request
        "c10903080111",
        "a10903",
    ],
)
def test_another_message_is_refused(message: str | int) -> None:
    schema = ACTION_REGISTRY[homematicip.SEND_MESSAGE_ACTION].schema
    with pytest.raises(cv.Invalid, match="Not a command"):
        schema({"id": "custom", "message": message})


_ENTITY = [{"platform": "homematicip", "homematicip_device_id": ID("light")}]


@pytest.mark.parametrize(
    ("switches", "lights", "expectation"),
    [
        ([{**_ENTITY[0], "type": "relay"}], [], contextlib.nullcontext()),
        ([], _ENTITY, contextlib.nullcontext()),
        ([], [], pytest.raises(cv.Invalid, match="needs a relay switch or a light")),
        (
            [{**_ENTITY[0], "type": "child_lock"}],
            [],
            pytest.raises(cv.Invalid, match="needs a relay switch or a light"),
        ),
    ],
    ids=["switch", "light", "neither", "child_lock"],
)
def test_turning_on_for_some_time_needs_a_relay_switch_or_light(
    set_full_config: SetFullConfig,
    switches: list[ConfigType],
    lights: list[ConfigType],
    expectation: contextlib.AbstractContextManager[Any],
) -> None:
    action = {homematicip.TURN_ON_FOR_ACTION: {"id": ID("light"), "duration": "5min"}}
    set_full_config(
        {
            "packet_interface": [LINK],
            "homematicip": HUB,
            "switch": switches,
            "light": lights,
            "button": [{"on_press": {"then": [action]}}],
        }
    )
    with expectation:
        homematicip.FINAL_VALIDATE_SCHEMA(HUB)


@pytest.mark.parametrize(
    ("extra", "match"),
    [
        ({"value": 256}, "does not fit into 1 byte"),
        ({"index": 255, "value": 1, "size": 2}, "after index 255"),
        ({"value": 1, "size": 3}, "at most 2"),
        ({"channel": 256, "value": 1}, "at most 255"),
    ],
)
def test_a_wrong_setting_is_refused(extra: ConfigType, match: str) -> None:
    schema = ACTION_REGISTRY[homematicip.WRITE_SETTING_ACTION].schema
    config = {"id": "custom", "channel": 3, "list": 1, "index": 0x91, **extra}
    with pytest.raises(cv.Invalid, match=match):
        schema(config)


@pytest.mark.parametrize(
    "extra",
    [
        {"index": 255, "value": 255},
        {"index": 254, "value": 0xFFFF, "size": 2},
        # The board checks it
        {"index": 255, "value": 0xFFFF, "size": Lambda("return 1;")},
    ],
)
def test_a_setting_up_to_the_limits_is_accepted(extra: ConfigType) -> None:
    schema = ACTION_REGISTRY[homematicip.WRITE_SETTING_ACTION].schema
    config = {"id": "custom", "channel": 255, "list": 255, **extra}
    assert schema(config)["value"] == extra["value"]


@pytest.mark.parametrize(
    "action",
    [
        homematicip.READ_SETTINGS_ACTION,
        homematicip.SEND_MESSAGE_ACTION,
        homematicip.WRITE_SETTING_ACTION,
    ],
)
@pytest.mark.parametrize(
    ("model", "expectation"),
    [
        ("custom", contextlib.nullcontext()),
        (MODEL, pytest.raises(cv.Invalid, match="needs a device of model 'custom'")),
    ],
)
def test_an_experiment_needs_a_custom_device(
    set_full_config: SetFullConfig,
    action: str,
    model: str,
    expectation: contextlib.AbstractContextManager[Any],
) -> None:
    id_ = ID("any", is_declaration=True)
    hub = {**HUB, "devices": [{"id": id_, "number": 1, "model": model}]}
    set_full_config(
        {
            "packet_interface": [LINK],
            "homematicip": hub,
            "button": [{"on_press": {"then": [{action: {"id": ID("any")}}]}}],
        },
        declare_ids=[(id_, ["homematicip", "devices", 0, "id"])],
    )
    with expectation:
        homematicip.FINAL_VALIDATE_SCHEMA(hub)


def test_an_update_keeps_the_devices_paired(test_main: str) -> None:
    """They only know this address, and only a device of the right type can be paired."""
    assert "new(homematicip_light) homematicip::Device(0x16AF6D, 355, 3)" in test_main
    assert "new(homematicip_shutter) homematicip::Device(0x16AF6F, 354, 3)" in test_main
    # The shutter gets its reports and its button
    assert "homematicip_homematicipcover_id->on_status(" in test_main
    assert "homematicip_shutter->calibrate();" in test_main


@pytest.mark.parametrize(
    ("extra", "match"),
    [
        ({"channel": 0}, "at least 1"),
        ({"channel": 3}, "at most 2"),
        ({}, "required key"),
    ],
)
def test_a_device_has_two_buttons(extra: ConfigType, match: str) -> None:
    with pytest.raises(cv.Invalid, match=match):
        event.CONFIG_SCHEMA(
            {"homematicip_device_id": "device", "name": "Button", **extra}
        )


@pytest.mark.parametrize("model", [PLUG, THERMOSTAT, VALVES])
def test_the_device_must_report_the_button(
    set_full_config: SetFullConfig, model: str
) -> None:
    _set_device(set_full_config, model)
    with pytest.raises(
        cv.Invalid, match=f"'{model}' does not report button 1"
    ) as error:
        event.FINAL_VALIDATE_SCHEMA(
            {"channel": 1, "homematicip_device_id": ID("device")}
        )
    assert error.value.path == ["channel"]


def test_a_button_is_linked_and_starts_its_event(test_main: str) -> None:
    assert "homematicip_light->add_button(1);" in test_main
    assert "homematicip_light->set_button_publisher(" in test_main
    assert 'event_types[] PROGMEM = {"press", "long_press"}' in test_main
    assert re.search(
        r"trigger_button\(::\w+, 1, esphome__arg_channel, esphome__arg_is_long\);",
        test_main,
    )


_VALVE = {"homematicip_device_id": "device", "name": "Valve", "channel": 1}


@pytest.mark.parametrize(
    ("extra", "match"),
    [
        ({"channel": 0}, "at least 1"),
        ({"channel": 9}, "at most 8"),
        ({"close_after": "599s"}, "at least 10min"),
        ({"close_after": "86401s"}, "at most 24h"),
    ],
)
def test_a_valve_option_beyond_the_limits_is_refused(
    extra: ConfigType, match: str
) -> None:
    with pytest.raises(cv.Invalid, match=match):
        valve.CONFIG_SCHEMA({**_VALVE, **extra})


def test_a_valve_can_close_after_ten_minutes() -> None:
    config = valve.CONFIG_SCHEMA({**_VALVE, "close_after": "10min"})
    assert config["close_after"].total_milliseconds == 600000


def test_the_valves_get_their_channels_and_times(test_main: str) -> None:
    device = "homematicip_floor_heating"
    first, second = (f"homematicip_homematicipvalve_id{end}" for end in ("", "_2"))
    assert f"new({device}) homematicip::Device(0x16AF72, 592, 1)" in test_main
    assert f"new({first}) homematicip::HomematicIPValve({device}, 1)" in test_main
    assert f"new({second}) homematicip::HomematicIPValve({device}, 8)" in test_main
    assert f"{second}->set_close_after(1800000);" in test_main
    assert test_main.count("->set_close_after(") == 1
    assert f"{first}->on_status(" in test_main
    assert f"{second}->on_status(" in test_main
    # Without it, the hub never sends their positions
    assert "USE_HOMEMATICIP_LEVELS" in {define.name for define in CORE.defines}


@pytest.mark.parametrize(
    ("key", "expected"),
    [
        ("energy", 28.3),
        ("power", 36.47),
        ("current", 0.167),
        ("voltage", 224.0),
        ("frequency", 49.98),
    ],
)
def test_the_readings_fit_a_recorded_value(key: str, expected: float) -> None:
    reading = sensor.READINGS[key]
    value = int.from_bytes(bytes.fromhex("00011B0E3F00A78C0FFE"), "big")
    number = value >> (80 - reading.first_bit - reading.bits) & (1 << reading.bits) - 1
    if reading.is_signed and number >> reading.bits - 1:
        number -= 1 << reading.bits
    assert number * reading.step + reading.offset == pytest.approx(expected)


@pytest.mark.parametrize("platform", [binary_sensor, sensor])
def test_a_sensor_entry_needs_a_sensor(platform: ModuleType) -> None:
    with pytest.raises(cv.Invalid, match="at least one of"):
        platform.CONFIG_SCHEMA({"homematicip_device_id": "device"})


def test_a_switch_is_a_relay_without_a_type() -> None:
    assert switch.CONFIG_SCHEMA({"name": "Office"})["type"] == "relay"


def test_a_thermostat_has_one_climate_entity(set_full_config: SetFullConfig) -> None:
    configs = [
        {
            "platform": "homematicip",
            "homematicip_device_id": ID("device"),
            "id": ID(name),
        }
        for name in ("first", "second")
    ]
    set_full_config({"climate": configs})
    with pytest.raises(cv.Invalid, match="only have one climate entity"):
        climate.FINAL_VALIDATE_SCHEMA(configs[1])


def test_the_settings_reach_the_thermostat(test_main: str) -> None:
    """With a wrong one the house heats when it should not, and the thermostat cannot tell."""
    heating, valve, lock, offset = (
        f"homematicip_thermostat_{key}_setting"
        for key in ("heating_type", "valve_type", "child_lock", "temperature_offset")
    )
    expected = (
        "homematicip::Device(0x16AF70, 397, 1)",
        "App.register_component_(homematicip_homematicipclimate_id,",
        "homematicip_homematicipclimate_id->on_status(",
        # Channel, list, index and size of each setting, and the values of the options
        f"new({heating}) homematicip::Setting(homematicip_thermostat, 8, 3, 55, 1);",
        f"{heating}->set_initial(1);",
        f"{heating}->set(index);",
        "select_applyselect_id->publish_state(esphome__arg_value);",
        (
            'select_options[] PROGMEM = {"Floor heating", "Floor heating low energy", "Radiator", '
            '"Passive convector", "Active convector"};'
        ),
        f"new({valve}) homematicip::Setting(homematicip_thermostat, 8, 1, 25, 1);",
        f"{valve}->set_initial(0);",
        f"{valve}->set(index);",
        "select_applyselect_id_2->publish_state(esphome__arg_value);",
        'select_options_2[] PROGMEM = {"Normally closed", "Normally open"};',
        f"new({lock}) homematicip::Setting(homematicip_thermostat, 0, 0, 13, 1);",
        f"{lock}->set(state);",
        "switch__applyswitch_id->publish_state((esphome__arg_value != 0));",
        f"new({offset}) homematicip::Setting(homematicip_thermostat, 1, 1, 49, 1);",
        f"{offset}->set(128 + lroundf(value * 10));",
        "number_applynumber_id->publish_state(((esphome__arg_value - 128) / 10.0f));",
        "number_range[] PROGMEM = {{-3.5f, 3.5f, 0.1f}};",
    )
    assert [code for code in expected if code not in test_main] == []
    # Without it, the hub never sends them
    assert "USE_HOMEMATICIP_SETTINGS" in {define.name for define in CORE.defines}
    # Two of them would overwrite each other in the flash. The thermostat gets them in this order.
    created = re.findall(r"new\((\w+)\) homematicip::Setting\(", test_main)
    assert len(created) == len(set(created)) == 9
    assert [name for name in created if "thermostat" in name][:2] == [heating, valve]


def test_the_time_for_the_slats_reaches_the_shutter(test_main: str) -> None:
    setting = "homematicip_shutter_slat_time_setting"
    expected = (
        f"new({setting}) homematicip::Setting(homematicip_shutter, 3, 1, 163, 2);",
        f"{setting}->set_initial(151);",
    )
    assert [code for code in expected if code not in test_main] == []


def test_the_setting_reaches_the_plug(test_main: str) -> None:
    setting = "homematicip_plug_turn_on_after_power_failure_setting"
    expected = (
        "homematicip::Device(0x16AF71, 273, 2)",
        f"new({setting}) homematicip::Setting(homematicip_plug, 3, 1, 145, 1);",
        f"{setting}->set(state ? 2 : 0);",
        "switch__applyswitch_id_2->publish_state((esphome__arg_value != 0));",
    )
    assert [code for code in expected if code not in test_main] == []


@pytest.mark.parametrize(
    ("direction", "index", "entity"),
    [("down", 157, "number_applynumber_id_2"), ("up", 159, "number_applynumber_id_3")],
)
def test_a_running_time_reaches_the_shutter(
    test_main: str, direction: str, index: int, entity: str
) -> None:
    setting = f"homematicip_shutter_running_time_{direction}_setting"
    expected = (
        f"new({setting}) homematicip::Setting(homematicip_shutter, 3, 1, {index}, 2);",
        f"{setting}->read_if_needed(esphome__arg_status)",
        "number_range_2[] PROGMEM = {{1.0f, 300.0f, 0.1f}};",
    )
    assert [code for code in expected if code not in test_main] == []
    # Each number must set and show its own time
    assert re.search(
        rf"{entity}__fn\([^)]*\) {{\s*::{setting}->set_running_time\(value\);",
        test_main,
    )
    assert re.search(
        rf"{setting}__value_fn\([^)]*\) {{\s*::{entity}->publish_state\("
        r"homematicip::decode_running_time\(esphome__arg_value\)\);",
        test_main,
    )
    # It would replace the one that the shutter measured
    assert f"{setting}->set_initial(" not in test_main


def test_unpairing_is_compiled_in_with_the_action(test_main: str) -> None:
    assert "->unpair(1);" in test_main
    assert "USE_HOMEMATICIP_UNPAIR" in {define.name for define in CORE.defines}


def test_a_number_entry_needs_a_number() -> None:
    with pytest.raises(cv.Invalid, match="at least one of"):
        number.CONFIG_SCHEMA({"homematicip_device_id": "device"})


def test_a_custom_device_is_asked_for_channel_0(test_main: str) -> None:
    assert "new(homematicip_custom_2) homematicip::Device(0x16B06A, 0, 0);" in test_main


def test_a_custom_device_hands_on_its_messages(test_main: str) -> None:
    """Of any type, and its state comes from the channel in the configuration."""
    expected = (
        "new(homematicip_custom) homematicip::Device(0x16B06B, 0, 3);",
        "homematicip_custom->add_on_message_callback(",
    )
    assert [code for code in expected if code not in test_main] == []
    assert "USE_HOMEMATICIP_CUSTOM" in {define.name for define in CORE.defines}


def test_a_custom_device_gets_commands(test_main: str) -> None:
    assert (
        'homematicip_custom->send_message(progmem_string(ESPHOME_F("86090204c8")));'
        in test_main
    )


def test_the_settings_of_a_custom_device_can_be_read_and_written(
    test_main: str,
) -> None:
    expected = (
        "homematicip_custom->read_settings(3, 1);",
        "homematicip_custom->write_setting(3, 1, 145, 1, 1);",
        "homematicip::Setting(homematicip_custom, 0, 0, 0, 1);",
    )
    assert [code for code in expected if code not in test_main] == []


def test_the_sensors_get_the_meter_and_the_signal(test_main: str) -> None:
    channel = "(homematicip_light->state_channel() + 4)"
    assert f"homematicip_light->add_status_channel({channel});" in test_main
    assert (
        f"esphome__arg_status.find(9, {channel}), 26, 14, 2, false, 0.01f, 0)"
        in test_main
    )
    assert (
        f"esphome__arg_status.find(9, {channel}), 68, 12, 0, true, 0.01f, 50)"
        in test_main
    )
    assert "homematicip_light->set_contact_publisher(" in test_main


def test_a_device_that_does_not_reply_is_not_connected(test_main: str) -> None:
    """The hub says whether the device replied, apart from the signal strength."""
    assert "homematicip_other_light->set_contact_publisher(" in test_main
    assert (
        "binary_sensor_binarysensor_id->publish_state(esphome__arg_connected);"
        in test_main
    )


def test_the_contact_gets_its_values(test_main: str) -> None:
    """As recorded: the state in channel 1, and the voltage of the battery in channel 0."""
    expected = (
        "homematicip::Device(0x16AF73, 257, 1, true)",
        "esphome__arg_status.find(3, 0), 0, 8, 0, false, 0.1f, 0)",
        "esphome__arg_status, homematicip_contact->state_channel())",
        "homematicip::publish_low_battery(",
    )
    assert [code for code in expected if code not in test_main] == []
