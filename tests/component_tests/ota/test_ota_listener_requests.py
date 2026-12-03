"""Tests for the OTA state listener requests and the defines they emit."""

from __future__ import annotations

import asyncio
from collections.abc import Callable

import pytest

import esphome.codegen as cg
from esphome.components import ota
from esphome.core import CORE


def _defines() -> set[str]:
    return {define.name for define in CORE.defines}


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
