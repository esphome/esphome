"""Tests for the configuration of the homematicip_monitor component."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.automation import ACTION_REGISTRY
from esphome.components import homematicip, homematicip_monitor
from esphome.config import Config
from esphome.core import CORE, ID
import esphome.final_validate as fv
from esphome.loader import get_component
from esphome.schema_extractors import SCHEMA_EXTRACT
from esphome.types import ConfigType

COMPONENTS = Path(__file__).parents[2] / "components"
HUB_FILES = {"homematicip.cpp", "homematicip.h", "relay.h", "status.cpp", "status.h"}
SHARED_FILES = {"frame.cpp", "frame.h", "pairing.cpp", "pairing.h"}


@pytest.fixture
def generate(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> Callable[..., str]:
    """Generates the code for the build test configuration of this component."""

    def generator(component: str, more: str = "") -> str:
        config = tmp_path / "test.yaml"
        config.write_text(
            "esphome:\n  name: test\nesp8266:\n  board: d1_mini\nlogger:\npackages:\n"
            f"  test: !include {COMPONENTS.as_posix()}/{component}/test.esp8266-ard.yaml\n"
            + more
        )
        return generate_main(config)

    return generator


def _homematicip_files() -> set[str]:
    return {file.resource for file in get_component("homematicip").resources}


def test_needs_no_hub(generate: Callable[..., str]) -> None:
    main_cpp = generate("homematicip_monitor")
    assert "HomematicIPMonitor(homematicip_monitor_link)" in main_cpp
    assert "homematicip::HomematicIP" not in main_cpp
    assert "time" not in CORE.loaded_integrations
    assert _homematicip_files() == SHARED_FILES


def test_a_hub_keeps_all_its_files(generate: Callable[..., str]) -> None:
    main_cpp = generate("homematicip")
    assert "homematicip::HomematicIP" in main_cpp
    assert _homematicip_files() == SHARED_FILES | HUB_FILES


def test_a_hub_and_the_monitor_can_share_a_radio(generate: Callable[..., str]) -> None:
    main_cpp = generate(
        "homematicip",
        more="homematicip_monitor:\n  packet_interface: homematicip_link\n",
    )
    assert "homematicip::HomematicIP" in main_cpp
    assert "HomematicIPMonitor(homematicip_link)" in main_cpp
    assert _homematicip_files() == SHARED_FILES | HUB_FILES


@pytest.mark.parametrize(
    ("link", "match"),
    [
        ({"max_packet_size": 60}, "at least 61"),
        ({"max_packet_size": 61, "fragmentation": {}}, "no layers"),
    ],
)
def test_a_link_that_does_not_fit_is_refused(link: ConfigType, match: str) -> None:
    config = Config()
    config.update({"packet_interface": [{"id": ID("link"), **link}]})
    fv.full_config.set(config)
    with pytest.raises(cv.Invalid, match=match):
        homematicip_monitor.FINAL_VALIDATE_SCHEMA({"packet_interface": ID("link")})


def test_the_code_is_checked_and_hidden() -> None:
    schema = ACTION_REGISTRY["homematicip_monitor.start"].schema
    config = {"id": ID("monitor")}
    code = "XX01SG3014F711A000000000000001DLK00112233445566778899AABBCCDDEEFF"
    assert isinstance(schema({**config, "code": code})["code"], cv.SensitiveStr)
    with pytest.raises(cv.Invalid, match="QR code"):
        schema({**config, "code": "XX01"})


def test_the_key_is_checked_and_hidden() -> None:
    schema = ACTION_REGISTRY["homematicip_monitor.resume"].schema
    config = {"id": ID("monitor")}
    key = "7E1C93A05BD2468F0E39C7614DB8F225"
    validated = schema({**config, "network_key": key})["network_key"]
    assert isinstance(validated, cv.SensitiveStr)
    for wrong in (key[:-1], f"{key}00", f"{key[:-1]}x"):
        with pytest.raises(cv.Invalid, match="Network key must"):
            schema({**config, "network_key": wrong})


def test_the_number_of_a_device_starts_at_1() -> None:
    schema = ACTION_REGISTRY["homematicip_monitor.select"].schema
    config = {"id": ID("monitor")}
    assert schema({**config, "device": 1})["device"] == 1
    with pytest.raises(cv.Invalid):
        schema({**config, "device": 0})


def test_the_language_schema_has_the_options_of_the_hub() -> None:
    assert homematicip.CONFIG_SCHEMA(SCHEMA_EXTRACT) is homematicip.HUB_SCHEMA
