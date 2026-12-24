"""Tests for the configuration of the homematicip component."""

import re

import pytest

from esphome import config_validation as cv
from esphome.components import homematicip
from esphome.core import ID
import esphome.final_validate as fv

KEY = "7E1C93A05BD2468F0E39C7614DB8F225"
SGTIN = "3014F711A000000000000001"
LABEL_KEY = "00112233445566778899AABBCCDDEEFF"
QR_CODE = f"XX01SG{SGTIN}DLK{LABEL_KEY}"


def _suggested_key() -> str:
    with pytest.raises(cv.Invalid) as error:
        homematicip.CONFIG_SCHEMA({"devices": [{"qr_code": QR_CODE}]})
    return re.search(r"network_key: ([0-9a-f]{32})\n", str(error.value.msg))[1]


def test_a_missing_network_key_suggests_a_new_one_each_time() -> None:
    first, second = _suggested_key(), _suggested_key()
    assert first != second
    config = {"network_key": first, "devices": [{"qr_code": QR_CODE}]}
    assert homematicip.CONFIG_SCHEMA(config)["network_key"] == first.upper()


def test_a_qr_code_may_be_pasted_with_spaces_and_in_lower_case() -> None:
    assert homematicip._validate_qr_code(f" {QR_CODE.lower()}\n") == QR_CODE


@pytest.mark.parametrize("value", [SGTIN, QR_CODE[:-1], f"{QR_CODE}0", ""])
def test_a_wrong_qr_code_is_refused_without_showing_it(value: str) -> None:
    with pytest.raises(cv.Invalid) as error:
        homematicip._validate_qr_code(value)
    assert not value or value not in str(error.value)


def test_a_device_can_be_listed_only_once() -> None:
    other_key = {"qr_code": f"XX01SG{SGTIN}DLK{LABEL_KEY[::-1]}"}
    with pytest.raises(cv.Invalid, match="more than once"):
        homematicip._validate_unique([{"qr_code": QR_CODE}, other_key])


def test_addresses_depend_only_on_the_configuration() -> None:
    key = bytes.fromhex(KEY)
    sgtin = bytes.fromhex(SGTIN)
    first = homematicip.derive_address(key, sgtin, set())
    assert first == homematicip.derive_address(key, sgtin, set())
    assert 0 < first <= 0xEFFFFF
    assert first != homematicip.derive_address(key[::-1], sgtin, set())
    assert first != homematicip.derive_address(key, sgtin, {first})


@pytest.mark.parametrize(
    ("link", "match"),
    [
        ({"id": ID("link"), "max_packet_size": 61}, None),
        ({"id": ID("link"), "max_packet_size": 60}, "at least 61"),
        ({"id": ID("link"), "max_packet_size": 61, "addressing": {}}, "without layers"),
        (
            {"id": ID("link"), "max_packet_size": 61, "reliability": {}},
            "without layers",
        ),
        # The id of a peer
        (
            {"id": ID("radio"), "addressing": {"peers": [{"id": ID("link")}]}},
            "without layers",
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
