"""Tests for the configuration of the homematicip component."""

import pytest

from esphome import config_validation as cv
from esphome.components import homematicip
from esphome.core import ID
import esphome.final_validate as fv

KEY = "7E1C93A05BD2468F0E39C7614DB8F225"
MODEL = "bosch_light_control"


@pytest.mark.parametrize(
    ("numbers", "match"),
    [([1, 1], "of its own"), ([0], "at least 1"), ([256], "at most 255"), ([], "")],
)
def test_wrong_numbers_are_refused(numbers: list[int], match: str) -> None:
    devices = [{"number": number, "model": MODEL} for number in numbers]
    with pytest.raises(cv.Invalid, match=match):
        homematicip.CONFIG_SCHEMA({"network_key": KEY, "devices": devices})


def test_the_model_is_required_and_known() -> None:
    with pytest.raises(cv.Invalid, match="required key not provided"):
        homematicip.CONFIG_SCHEMA({"network_key": KEY, "devices": [{"number": 1}]})
    devices = [{"number": 1, "model": "HmIP-BROLL"}]
    with pytest.raises(cv.Invalid, match="Unknown value"):
        homematicip.CONFIG_SCHEMA({"network_key": KEY, "devices": devices})


@pytest.mark.parametrize(
    ("link", "match"),
    [
        ({"id": ID("link"), "max_packet_size": 61}, None),
        ({"id": ID("link"), "max_packet_size": 60}, "at least 61"),
        ({"id": ID("link"), "max_packet_size": 61, "addressing": {}}, "no layers"),
        (
            {"id": ID("link"), "max_packet_size": 61, "reliability": {}},
            "no layers",
        ),
        # The id of a peer
        (
            {"id": ID("radio"), "addressing": {"peers": [{"id": ID("link")}]}},
            "no layers",
        ),
    ],
)
def test_the_packet_interface_must_pass_plain_packets(
    link: dict, match: str | None
) -> None:
    token = fv.full_config.set({"packet_interface": [link]})
    try:
        if match is None:
            homematicip.FINAL_VALIDATE_SCHEMA({"packet_interface": ID("link")})
            return
        with pytest.raises(cv.Invalid, match=match):
            homematicip.FINAL_VALIDATE_SCHEMA({"packet_interface": ID("link")})
    finally:
        fv.full_config.reset(token)
