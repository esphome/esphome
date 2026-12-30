"""Tests for the linker wraps emitted by the wifi codegen."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE

AES_WRAP = "-Wl,--wrap=rijndaelKeySetupEnc"
CYW43_EVENT_WRAP = "-Wl,--wrap=cyw43_cb_process_async_event"
CYW43_JOIN_WRAP = "-Wl,--wrap=cyw43_ll_wifi_join"


@pytest.mark.parametrize(
    ("flag", "config_file", "wrapped"),
    [
        (AES_WRAP, "bare.yaml", True),
        (AES_WRAP, "ap_only.yaml", True),
        (AES_WRAP, "three_networks.yaml", True),
        # The Enterprise TLS client needs AES-256, which the ROM cannot expand
        (AES_WRAP, "eap.yaml", False),
        (AES_WRAP, "eap_mixed.yaml", False),
        (AES_WRAP, "bare_ln882x.yaml", False),
        # Without it a station would never count as joined, so it does not depend on the AP
        (CYW43_EVENT_WRAP, "bare_rp2040.yaml", True),
        (CYW43_EVENT_WRAP, "ap_rp2040.yaml", True),
        (CYW43_EVENT_WRAP, "bare.yaml", False),
        (CYW43_JOIN_WRAP, "bare_rp2040.yaml", True),
        (CYW43_JOIN_WRAP, "bare.yaml", False),
    ],
)
def test_wrap_flag(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    flag: str,
    config_file: str,
    wrapped: bool,
) -> None:
    generate_main(component_config_path(config_file))
    assert (flag in CORE.build_flags) is wrapped
