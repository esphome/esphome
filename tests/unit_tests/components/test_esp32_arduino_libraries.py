"""Tests for esp32 enabling the Arduino libraries that cg.add_library() added."""

from __future__ import annotations

import pytest

from esphome.components import esp32
from esphome.const import (
    KEY_CORE,
    KEY_TARGET_FRAMEWORK,
    KEY_TARGET_PLATFORM,
    Framework,
    Platform,
)
from esphome.core import CORE, Library


@pytest.fixture(autouse=True)
def esp32_arduino_core() -> None:
    CORE.reset()
    CORE.data[KEY_CORE] = {
        KEY_TARGET_PLATFORM: str(Platform.ESP32),
        KEY_TARGET_FRAMEWORK: str(Framework.ARDUINO),
    }
    CORE.data[esp32.KEY_ESP32] = {
        esp32.KEY_ARDUINO_LIBRARIES: set(),
        esp32.KEY_EXCLUDE_COMPONENTS: set(
            esp32.ARDUINO_LIBRARY_IDF_COMPONENTS["Ethernet"]
        ),
    }


def _enabled() -> set[str]:
    return CORE.data[esp32.KEY_ESP32][esp32.KEY_ARDUINO_LIBRARIES]


@pytest.mark.asyncio
async def test_enables_added_disabled_libraries() -> None:
    """Disabled Arduino libraries that were added are enabled with their dependencies."""
    CORE.add_library(Library("Ethernet", None))
    CORE.add_library(Library("arduino/Wire", None))
    CORE.add_library(Library("SomeOtherLib", "1.0.0"))

    await esp32._enable_added_arduino_libraries()

    assert _enabled() == {"Ethernet", "Network", "Wire"}
    # The IDF components the library needs are no longer excluded
    assert not CORE.data[esp32.KEY_ESP32][esp32.KEY_EXCLUDE_COMPONENTS]


@pytest.mark.asyncio
async def test_enables_nothing_without_disabled_libraries() -> None:
    """Libraries that Arduino does not bundle leave the enabled set empty."""
    CORE.add_library(Library("SomeOtherLib", "1.0.0"))

    await esp32._enable_added_arduino_libraries()

    assert _enabled() == set()


def test_sees_libraries_added_after_it_was_queued() -> None:
    """The job reads the libraries when it runs, so a later cg.add_library() counts."""
    CORE.add_job(esp32._enable_added_arduino_libraries)
    CORE.add_library(Library("WiFi", None))

    CORE.flush_tasks()

    assert _enabled() == {"WiFi", "Network"}
