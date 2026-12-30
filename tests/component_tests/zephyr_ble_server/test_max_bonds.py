"""Tests for the number of bonds that zephyr_ble_server keeps."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.zephyr import zephyr_data
from esphome.components.zephyr.const import KEY_PRJ_CONF
from esphome.components.zephyr_ble_server import CONF_MAX_BONDS, CONFIG_SCHEMA
import esphome.config_validation as cv
from esphome.const import PlatformFramework

from ..types import SetCoreConfigCallable


@pytest.mark.parametrize(
    ("fixture", "expected"),
    [
        ("no_request.yaml", None),
        # One more than the bonds, for the next pairing attempt
        ("pairing.yaml", 2),
        ("pairing_max_bonds.yaml", 4),
    ],
)
def test_max_paired_prj_conf(
    fixture: str,
    expected: int | None,
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    generate_main(component_config_path(fixture))
    prj_conf = zephyr_data()[KEY_PRJ_CONF][""]
    assert prj_conf.get("CONFIG_BT_MAX_PAIRED", (None,))[0] == expected


def test_max_bonds_requires_pairing(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(PlatformFramework.NRF52_ZEPHYR)
    with pytest.raises(cv.Invalid, match="on_numeric_comparison_request"):
        CONFIG_SCHEMA({CONF_MAX_BONDS: 2})
