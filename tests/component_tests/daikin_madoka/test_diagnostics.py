"""Test the Madoka diagnostics configuration."""

import pytest

from esphome.__main__ import generate_cpp_contents
from esphome.config import validate_config
from esphome.core import CORE

BASE = {"name": "Madoka", "ble_client_id": "controller"}


@pytest.mark.parametrize("enabled", [False, True])
def test_diagnostics(enabled: bool) -> None:
    """Only enable diagnostics on the requested climate instance."""
    climate_opts = {"diagnostics": True} if enabled else {}
    options = {}
    cfg = validate_config(
        {
            "esphome": {"name": "test-madoka"},
            "esp32": {"board": "esp32dev", "framework": {"type": "esp-idf"}},
            "esp32_ble_tracker": {},
            "esp32_ble": {"io_capability": "display_yes_no"},
            "ble_client": [{"id": "controller", "mac_address": "00:00:00:00:00:01"}],
            "climate": [{"platform": "daikin_madoka", **BASE, **climate_opts}],
            **options,
        },
        {},
    )
    assert not cfg.errors
    CORE.config = cfg
    generate_cpp_contents(cfg)
    defines = {define.name for define in CORE.defines}
    assert ("USE_DAIKIN_MADOKA_DIAGNOSTICS" in defines) == enabled
    assert ("->enable_diagnostics();" in CORE.cpp_main_section) == enabled
