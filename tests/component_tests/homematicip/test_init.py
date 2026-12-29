"""Tests for the configuration of the homematicip component."""

from collections.abc import Callable
from pathlib import Path
from types import ModuleType
from typing import Any

import pytest

from esphome import config_validation as cv
from esphome.components import homematicip
from esphome.components.homematicip import button, cover, switch
from esphome.components.tcp.packet_interface import TcpPacketInterface
from esphome.config import Config
from esphome.core import ID, Lambda
import esphome.final_validate as fv
from esphome.types import ConfigType

KEY = "7E1C93A05BD2468F0E39C7614DB8F225"
MODEL = "bosch-light-control"
SHUTTER_MODEL = "bosch-shutter-control"
CODE = "XX01SG3014F711A000000000000001DLK00112233445566778899AABBCCDDEEFF"
LINK = {"id": ID("link"), "max_packet_size": 61}
HUB = {"id": ID("hub"), "packet_interface": ID("link"), "devices": [{"number": 1}]}

SetFullConfig = Callable[[dict[str, Any]], None]


@pytest.fixture
def set_full_config() -> SetFullConfig:
    """Sets the configuration that final validation sees; the autouse fixture restores it."""

    def setter(full_config: dict[str, Any]) -> None:
        config = Config()
        config.update(full_config)
        fv.full_config.set(config)

    return setter


def _pair(number: int | Lambda) -> ConfigType:
    return {"homematicip.pair": {"id": ID("hub"), "number": number, "code": CODE}}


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
        ({"number": 1}, "required key not provided"),
        ({"number": 1, "model": "HmIP-BROLL"}, "Unknown value"),
    ],
)
def test_the_model_is_required_and_known(device: ConfigType, match: str) -> None:
    with pytest.raises(cv.Invalid, match=match):
        homematicip.CONFIG_SCHEMA({"network_key": KEY, "devices": [device]})


def test_the_models_fit_the_device() -> None:
    """The C++ side keeps the type in 16 bits and the channel in 8."""
    for _, type_, channel in homematicip.MODELS.values():
        assert 0 <= type_ <= 0xFFFF
        assert 0 <= channel < 0xFF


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


@pytest.mark.parametrize("number", [1, Lambda("return 3;")])
def test_pairing_a_configured_device_is_accepted(
    set_full_config: SetFullConfig, number: int | Lambda
) -> None:
    set_full_config(
        {
            "packet_interface": [LINK],
            "homematicip": HUB,
            "button": [{"on_press": {"then": [_pair(number)]}}],
        }
    )
    homematicip.FINAL_VALIDATE_SCHEMA(HUB)


def test_pairing_a_device_that_is_not_configured_is_refused(
    set_full_config: SetFullConfig,
) -> None:
    set_full_config(
        {
            "packet_interface": [LINK],
            "homematicip": HUB,
            "button": [{"on_press": {"then": [_pair(2)]}}],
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


@pytest.mark.parametrize(
    ("platform", "model", "match"),
    [
        (cover, MODEL, f"needs a shutter, but '{MODEL}' is a relay"),
        (switch, SHUTTER_MODEL, f"needs a relay, but '{SHUTTER_MODEL}' is a shutter"),
    ],
)
def test_an_entity_needs_a_device_of_its_kind(
    platform: ModuleType, model: str, match: str
) -> None:
    device = ID("device", is_declaration=True, type=homematicip.Device)
    full_config = Config()
    full_config["homematicip"] = {"devices": [{"id": device, "model": model}]}
    full_config.declare_ids.append((device, ["homematicip", "devices", 0, "id"]))
    fv.full_config.set(full_config)
    with pytest.raises(cv.Invalid, match=match) as error:
        platform.FINAL_VALIDATE_SCHEMA({"homematicip_device_id": ID("device")})
    assert error.value.path == ["homematicip_device_id"]


def test_a_calibration_needs_a_cover_for_the_same_device() -> None:
    entry = {"platform": "homematicip", "homematicip_device_id": ID("shutter")}
    full_config = Config()
    full_config["cover"] = [entry]
    fv.full_config.set(full_config)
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


def _generate(generate_main: Callable[[str | Path], str], folder: Path) -> str:
    components = Path(__file__).parents[2] / "components"
    config = folder / "test.yaml"
    config.write_text(
        "esphome:\n  name: test\nesp8266:\n  board: d1_mini\npackages:\n"
        f"  homematicip: !include {components.as_posix()}/homematicip/test.esp8266-ard.yaml\n"
    )
    return generate_main(config)


def test_an_update_keeps_the_devices_paired(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> None:
    """They only know this address, and only a device of the right type can be paired."""
    main = _generate(generate_main, tmp_path)
    assert "new(homematicip_light) homematicip::Device(0x16AF6D, 355, 3)" in main
    assert "new(homematicip_shutter) homematicip::Device(0x16AF6F, 354, 3)" in main


def test_a_shutter_gets_its_reports_and_its_button(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> None:
    main = _generate(generate_main, tmp_path)
    assert "homematicip_homematicipcover_id->on_status(" in main
    assert "homematicip_shutter->calibrate();" in main
