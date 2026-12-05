"""Tests for the on_* automations every OTA platform gets from ota_to_code."""

from __future__ import annotations

import asyncio
from collections.abc import Callable

import pytest

import esphome.codegen as cg
from esphome.components import ota
from esphome.core import CORE

AUTOMATIONS_YAML = "tests/component_tests/ota/test_ota_automations.yaml"
PLAIN_YAML = "tests/component_tests/ota/test_esphome_ota_plain.yaml"


def _code(main_cpp: str) -> str:
    """The generated C++ without the YAML that generate_main echoes as comments."""
    return "\n".join(
        line for line in main_cpp.splitlines() if not line.lstrip().startswith("//")
    )


def _defines() -> set[str]:
    return {define.name for define in CORE.defines}


def _define_value(name: str) -> object:
    return next(define.value for define in CORE.defines if define.name == name)


def test_ota_automations_generated(generate_main: Callable[[str], str]) -> None:
    """Every key builds its automation on every platform and compiles in the
    state notifications."""
    main_cpp = _code(generate_main(AUTOMATIONS_YAML))
    for message in (
        "native begin",
        "native progress %.1f",
        "native end",
        "native abort",
        "native error %u",
        "native state %d",
        "native second state",
        "web begin",
        "web abort",
        "http end",
    ):
        assert message in main_cpp
    assert "USE_OTA_STATE_LISTENER" in _defines()
    # The triggers are callbacks, so no add_state_listener() list and no global listener slot
    assert "USE_OTA_COMPONENT_STATE_LISTENER" not in _defines()
    assert str(_define_value("ESPHOME_OTA_GLOBAL_LISTENER_COUNT")) == "0"


def test_ota_automations_are_callbacks(generate_main: Callable[[str], str]) -> None:
    """Each automation is one callback on the list every OTA component shares,
    filtered on its component and state; the list is sized for all of them."""
    main_cpp = generate_main(AUTOMATIONS_YAML)
    assert main_cpp.count("ota::OTAComponent::add_state_callback(") == 10
    assert main_cpp.count("component == ::ota_native") == 7
    assert main_cpp.count("component == ::ota_web") == 2
    assert main_cpp.count("component == ::ota_http") == 1
    assert main_cpp.count("!component->is_failed()") == 10
    assert "Trigger" not in main_cpp
    assert "__fn(progress);" in main_cpp
    assert "__fn(error);" in main_cpp
    assert "__fn(state);" in main_cpp
    counts = {d.name: str(d.value) for d in CORE.defines}
    assert counts["OTA_STATE_CALLBACK_COUNT"] == "10"


def test_ota_without_automations_skips_state_listener(
    generate_main: Callable[[str], str],
) -> None:
    """Without automations or listeners the state notifications compile out."""
    generate_main(PLAIN_YAML)
    assert (
        not {
            "USE_OTA_STATE_LISTENER",
            "USE_OTA_COMPONENT_STATE_LISTENER",
            "OTA_STATE_CALLBACK_COUNT",
        }
        & _defines()
    )


@pytest.mark.parametrize(
    ("request_fn", "component_listener", "global_slots"),
    [
        (ota.request_ota_global_state_listener, False, 1),
        (ota.request_ota_state_listeners, True, 1),
        (ota.request_ota_component_state_listeners, True, 0),
    ],
)
def test_listener_requests(
    request_fn: Callable[[], None], component_listener: bool, global_slots: int
) -> None:
    """Only the requests that offer add_state_listener() compile in the per-component list."""
    request_fn()
    asyncio.run(ota.final_step())
    defines = _defines()
    assert "USE_OTA_STATE_LISTENER" in defines
    assert ("USE_OTA_COMPONENT_STATE_LISTENER" in defines) is component_listener
    assert cg.get_slot_count(ota.GLOBAL_LISTENER_COUNT_DEFINE) == global_slots
