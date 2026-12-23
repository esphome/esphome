"""Shared helpers for component tests."""

from __future__ import annotations

import re

from esphome import codegen as cg
from esphome.config import Config
from esphome.const import CONF_ID
from esphome.core import ID
from esphome.types import ConfigType, TemplateArgsType
from tests.testing_helpers import get_define_value  # noqa: F401  # re-exported for the component tests

INTERNAL_BIT = 1 << 24


def extract_packed_value(main_cpp: str, var_name: str) -> int:
    """Extract the packed-fields argument from the entity's configure call.

    Matches ``var->configure_entity_(name, hash, packed)`` and the listed entities'
    ``esphome::Application::configure_<entity>(var, name, hash, packed)``.
    """
    escaped_var = re.escape(var_name)
    name_re = r'ESPHOME_PSTR\("(?:\\.|[^"\\])*"\)'
    legacy_pattern = (
        rf"{escaped_var}->configure_entity_\(" + name_re + r",\s*\w+,\s*(\d+)\)"
    )
    combined_pattern = (
        rf"esphome::Application::configure_\w+\(\s*{escaped_var}\s*,\s*"
        + name_re
        + r",\s*\w+,\s*(\d+)\)"
    )
    match = re.search(combined_pattern, main_cpp) or re.search(legacy_pattern, main_cpp)
    assert match, f"configure call not found for {var_name}"
    return int(match.group(1))


def static_function_body(main_cpp: str, name: str) -> str:
    """Body of the generated ``static void name(...)`` function, without its braces."""
    match = re.search(
        rf"static void {re.escape(name)}\([^;{{]*\) \{{\n(.*?)\n\}}",
        main_cpp,
        re.DOTALL,
    )
    assert match is not None, f"{name} not defined"
    return match.group(1)


def constructed(main_cpp: str, var: str) -> str:
    """The expression placement-new builds ``var`` with, e.g. ``Foo<bar>()``."""
    match = re.search(rf"\bnew\({var}\) (.*?);\n", main_cpp, re.DOTALL)
    assert match is not None, var
    return match.group(1)


def function_body(main_cpp: str, name: str) -> str:
    """The body of the generated ``static void name(...)``."""
    match = re.search(
        rf"static void {name}\([^;{{]*\) \{{(.*?)\n\}}\n", main_cpp, re.DOTALL
    )
    assert match is not None, name
    return match.group(1)


def callback_function(main_cpp: str, var: str) -> str:
    """The function a callback component ``var`` is built on, its first template argument."""
    match = re.match(r"[\w:]+<(\w+)[,>]", constructed(main_cpp, var))
    assert match is not None, var
    return match.group(1)


def delayed_automation(
    main_cpp: str, function: str, args: str = "", types: str = ""
) -> str:
    """The Automation that ``function`` triggers with ``args``, checked to hold a delay."""
    match = re.fullmatch(
        rf"\n  ::(\w+)->trigger\({re.escape(args)}\);",
        function_body(main_cpp, function),
    )
    assert match is not None, function
    automation = match.group(1)
    assert f"new({automation}) Automation<{types}>();" in main_cpp
    assert re.search(rf"{automation}->add_action\(delayaction_id\w*\);", main_cpp)
    return automation


# ESPBTUUID constant for ABCDABCD-ABCD-ABCD-ABCD-ABCDABCDABCD (bytes in BLE wire order).
BLE_UUID128_FACTORY = (
    "from_raw(std::array<uint8_t, 16>{" + ", ".join(["0xCD", "0xAB"] * 8) + "}.data())"
)


def ble_adv_matches(main_cpp: str) -> list[str]:
    """AdvDataMatch initializer of each generated BLEAdvertiseDataTrigger, in config order."""
    constants = dict(
        re.findall(
            r"static constexpr ble_device_base::AdvDataMatch (\w+)\[\] PROGMEM = "
            r"\{ble_device_base::AdvDataMatch\{\n(.*?)\n\}\};",
            main_cpp,
            re.DOTALL,
        )
    )
    return [
        " ".join(line.strip() for line in constants[name].splitlines())
        for name in re.findall(r"BLEAdvertiseDataTrigger\(\w+, (\w+)\);", main_cpp)
    ]


def ble_adv_match(
    factory: str, *, manufacturer: bool = False, mac: str | None = None
) -> str:
    """Expected ble_adv_matches() entry."""
    return (
        f".address = {mac or 0}, "
        f".uuid = ble_device_base::ESPBTUUID::{factory}, "
        f".manufacturer = {'true' if manufacturer else 'false'}, "
        f".has_address = {'false' if mac is None else 'true'},"
    )


def uart_full_config(
    uarts: list[ConfigType] | None = None, **domains: list[ConfigType]
) -> Config:
    """A full config declaring uart_0 and uart_1 (or uarts), as the ID pass leaves it."""
    uarts = uarts or [{CONF_ID: ID("uart_0")}, {CONF_ID: ID("uart_1")}]
    full = Config()
    full["uart"] = uarts
    for index, uart_conf in enumerate(uarts):
        full.declare_ids.append((uart_conf[CONF_ID], ["uart", index, CONF_ID]))
    full.update(domains)
    return full


def listener_blocks(main_cpp: str) -> str:
    """The flash listener blocks of ``main_cpp`` with whitespace collapsed; they must exist."""
    text = " ".join(main_cpp.split())
    # The table's name gets a numbered suffix when a config id takes it, so find it by its declaration
    marker = "ESPHOME_FLASH_CONSTINIT static const struct {"
    assert marker in text, "no flash listener blocks"
    start = text.index(marker)
    return text[start : text.index("esphome::install_flash_callbacks(", start)]


def listener_record(blocks: str, entity: str, member: str) -> str:
    """The entries of ``entity``'s ``member`` record in ``blocks`` from ``listener_blocks``."""
    marker = f"__{entity}__pstorage))->{member}"
    assert marker in blocks, f"no {member} record for {entity}"
    start = blocks.index(marker)
    # A record ends its last entry, its entry list and itself together
    return blocks[start : blocks.index("}}}", start) + 3]


KEY_ENTITY = cg.esphome_ns.namespace("keys").class_("Key")


def static_key(name: str) -> cg.MockObj:
    """A test entity made with ``cg.new_Pvariable``, as an entity with listeners must be."""
    return cg.new_Pvariable(ID(name, is_declaration=True, type=KEY_ENTITY))


def key_listeners(params: TemplateArgsType | None = None) -> cg.EntityListeners:
    """Listeners on the ``press_callback_`` of a test entity type."""
    return cg.EntityListeners(KEY_ENTITY, "press_callback_", params or [])
