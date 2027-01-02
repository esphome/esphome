"""Shared helpers for the network component tests."""

from esphome.components.esp32.const import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
from esphome.core import CORE


def define_value(name: str) -> str | None:
    """Return a generated C++ define's value as text, or None when it is not defined."""
    define = next((d for d in CORE.defines if d.name == name), None)
    return None if define is None else str(define.value)


def sdkconfig_option(name: str) -> int | bool | None:
    """Return a generated sdkconfig value, or None when unset or not ESP32."""
    if KEY_ESP32 not in CORE.data:
        return None
    return CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS].get(name)
