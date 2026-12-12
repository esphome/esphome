"""Tests for the usb_host full_speed_only option."""

from collections.abc import Callable

import pytest

from esphome import config_validation as cv
from esphome.components import usb_host
from esphome.components.esp32 import (
    VARIANT_ESP32H4,
    VARIANT_ESP32P4,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
)
from esphome.core import CORE
from tests.component_tests.types import SetCoreConfigCallable
from tests.component_tests.usb_host import set_variant

DEFINE = "USE_USB_HOST_FULL_SPEED_ONLY"
WRAPS = {"-Wl,--wrap=hcd_port_command", "-Wl,--undefined=__wrap_hcd_port_command"}


@pytest.mark.parametrize(
    ("yaml", "enabled"),
    [("usb_host_full_speed_only.yaml", True), ("usb_host.yaml", False)],
)
def test_full_speed_only_emits_the_define_and_wraps(
    generate_main: Callable[[str], str], yaml: str, enabled: bool
) -> None:
    generate_main(f"tests/component_tests/usb_host/{yaml}")
    assert (DEFINE in {define.name for define in CORE.defines}) is enabled
    assert (set(CORE.build_flags) >= WRAPS) is enabled


@pytest.mark.parametrize(
    "variant", [VARIANT_ESP32S2, VARIANT_ESP32S3, VARIANT_ESP32S31, VARIANT_ESP32H4]
)
def test_full_speed_only_is_refused_without_a_high_speed_port(
    set_core_config: SetCoreConfigCallable, variant: str
) -> None:
    set_variant(set_core_config, variant, cv.Version(6, 1, 1))
    with pytest.raises(cv.Invalid, match="full_speed_only is only available on"):
        usb_host.CONFIG_SCHEMA({usb_host.CONF_FULL_SPEED_ONLY: True})


@pytest.mark.parametrize(
    ("idf", "accepted"),
    [
        (cv.Version(5, 3, 2), False),
        (cv.Version(5, 3, 3), True),
        (cv.Version(6, 1, 1), True),
    ],
)
def test_full_speed_only_needs_esp_idf_5_3_3(
    set_core_config: SetCoreConfigCallable, idf: cv.Version, accepted: bool
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4, idf)
    config = {usb_host.CONF_FULL_SPEED_ONLY: True}
    if accepted:
        assert usb_host.CONFIG_SCHEMA(config)[usb_host.CONF_FULL_SPEED_ONLY] is True
    else:
        with pytest.raises(cv.Invalid, match="requires ESP-IDF 5.3.3 or newer"):
            usb_host.CONFIG_SCHEMA(config)
