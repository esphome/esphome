"""Code generation for ATM90E32 calibration and recovery buttons."""

from collections.abc import Callable
from pathlib import Path

from esphome.config_validation import NAME_MAX_LENGTH
from esphome.const import (
    CONF_DEVICE_ID,
    CONF_DISABLED_BY_DEFAULT,
    CONF_INTERNAL,
    CONF_NAME,
)
from esphome.core import CORE

YAML = Path(__file__).with_name("calibration_buttons.yaml")


def test_run_buttons_have_explicit_clear_controls(
    generate_main: Callable[[str | Path], str],
) -> None:
    main_cpp = generate_main(YAML)
    run_only, explicit = CORE.config["button"]

    for kind in ("gain", "offset", "power_offset"):
        run = run_only[f"run_{kind}_calibration"]
        clear = run_only[f"clear_{kind}_calibration"]
        assert clear[CONF_DISABLED_BY_DEFAULT]
        assert clear.get(CONF_INTERNAL, False) == (kind == "offset")
        assert clear.get(CONF_DEVICE_ID) == run.get(CONF_DEVICE_ID)
        assert len(clear[CONF_NAME].encode("utf-8")) <= NAME_MAX_LENGTH
        assert f"atm90e32::ATM90E32Component::clear_{kind}_calibrations" in main_cpp

    assert run_only["clear_gain_calibration"][CONF_NAME] == (
        "Clear Gain Calibration for Gain Reference"
    )
    custom_clear = explicit["clear_power_offset_calibration"]
    assert custom_clear[CONF_NAME] == "Reset Power Offsets"
    assert not custom_clear[CONF_DISABLED_BY_DEFAULT]
