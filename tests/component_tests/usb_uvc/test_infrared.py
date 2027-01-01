"""Tests for the infrared camera of usb_uvc."""

from collections.abc import Callable

import pytest

from esphome import config_validation as cv
from esphome.components.esp32 import VARIANT_ESP32P4
from esphome.components.usb_uvc import CONF_USB_UVC_ID, switch
from esphome.const import CONF_ID, CONF_INFRARED
from esphome.core import ID
import esphome.final_validate as fv
from tests.component_tests.types import SetCoreConfigCallable
from tests.component_tests.usb_host import set_variant


def test_infrared_camera_and_switch(generate_main: Callable[[str], str]) -> None:
    main_cpp = generate_main("tests/component_tests/usb_uvc/usb_uvc_infrared.yaml")

    assert "set_infrared_camera(jpeg_encoder, 640, 360)" in main_cpp
    assert "set_infrared(state)" in main_cpp


@pytest.mark.parametrize("infrared", [True, False])
def test_switch_needs_the_infrared_camera(
    set_core_config: SetCoreConfigCallable,
    monkeypatch: pytest.MonkeyPatch,
    infrared: bool,
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    hub = {CONF_ID: ID("cam"), **({CONF_INFRARED: {}} if infrared else {})}
    monkeypatch.setattr(fv, "get_declaring_config", lambda id_: hub)
    config = {CONF_USB_UVC_ID: ID("cam"), CONF_INFRARED: {}}

    if infrared:
        switch.FINAL_VALIDATE_SCHEMA(config)
        return
    with pytest.raises(cv.Invalid, match="Add 'infrared' to usb_uvc"):
        switch.FINAL_VALIDATE_SCHEMA(config)
