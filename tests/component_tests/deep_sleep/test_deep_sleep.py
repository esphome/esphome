"""Tests for the deep sleep component."""

from collections.abc import Callable
from pathlib import Path
import re

import pytest

from esphome import config as esphome_config, config_validation as cv
from esphome.components import deep_sleep
from esphome.components.esp32 import (
    KEY_BOARD,
    KEY_VARIANT,
    VARIANT_ESP32,
    VARIANT_ESP32C2,
    VARIANT_ESP32C3,
    VARIANT_ESP32C6,
    VARIANT_ESP32H2,
    VARIANT_ESP32H4,
    VARIANT_ESP32H21,
    VARIANT_ESP32P4,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
)
from esphome.const import CONF_WAKEUP_PIN, PlatformFramework
from esphome.core import CORE

from ..helpers import callback_function, constructed, function_body
from ..types import SetCoreConfigCallable

# Bit pattern of 700.0f, the on_wake setup priority
PRIORITY_700_BITS = "0x442F0000"


def test_deep_sleep_setup(generate_main):
    """
    When the deep sleep is set in the yaml file, it should be registered in main
    """
    main_cpp = generate_main("tests/component_tests/deep_sleep/test_deep_sleep1.yaml")

    assert (
        "static deep_sleep::DeepSleepComponent *const deepsleep = reinterpret_cast<deep_sleep::DeepSleepComponent *>(deep_sleep__deepsleep__pstorage);"
        in main_cpp
    )
    assert "new(deepsleep) deep_sleep::DeepSleepComponent();" in main_cpp
    assert "App.register_component_(deepsleep, " in main_cpp


def test_deep_sleep_sleep_duration(generate_main):
    """
    When deep sleep is configured with sleep duration, it should be set.
    """
    main_cpp = generate_main("tests/component_tests/deep_sleep/test_deep_sleep1.yaml")

    assert "deepsleep->set_sleep_duration(60000);" in main_cpp


def test_deep_sleep_run_duration_simple(generate_main):
    """
    When deep sleep is configured with run duration, it should be set.
    """
    main_cpp = generate_main("tests/component_tests/deep_sleep/test_deep_sleep1.yaml")

    assert "deepsleep->set_run_duration(10000);" in main_cpp


def test_deep_sleep_on_wake_callback(generate_main) -> None:
    """A component-level on_wake builds a WakeCallback on a function taking the wakeup cause."""
    main_cpp = generate_main("tests/component_tests/deep_sleep/test_deep_sleep3.yaml")

    var = "deep_sleep_wakecallback_id"
    function = callback_function(main_cpp, var)
    assert (
        constructed(main_cpp, var)
        == f"deep_sleep::WakeCallback<{function}, {PRIORITY_700_BITS}>()"
    )
    assert (
        f"static void {function}(const std::remove_cvref_t<deep_sleep::WakeupCause> & cause)"
        in main_cpp
    )
    assert "cause %d" in function_body(main_cpp, function)


def test_deep_sleep_ext1_on_wake_callbacks(generate_main) -> None:
    """
    Each esp32_ext1_wakeup pin with an on_wake automation gets its own
    Ext1WakeCallback with the pin number, and all pins (including the legacy
    bare-pin shorthand) contribute to the ext1 wakeup mask.
    """
    main_cpp = generate_main("tests/component_tests/deep_sleep/test_deep_sleep3.yaml")

    for var, pin, text in (
        ("deep_sleep_ext1wakecallback_id", 2, "left"),
        ("deep_sleep_ext1wakecallback_id_2", 4, "right"),
    ):
        function = callback_function(main_cpp, var)
        assert (
            constructed(main_cpp, var)
            == f"deep_sleep::Ext1WakeCallback<{function}, {PRIORITY_700_BITS}, {pin}>()"
        )
        assert text in function_body(main_cpp, function)
    # GPIO13 has no on_wake, so no callback is created for it
    assert len(re.findall(r"new\(\w+\) deep_sleep::Ext1WakeCallback<", main_cpp)) == 2
    # mask covers GPIO2, GPIO4 and GPIO13
    assert ".mask = 8212," in main_cpp


def test_deep_sleep_no_on_wake_no_callbacks(generate_main) -> None:
    """Without any on_wake automations, no wake callback code is generated."""
    main_cpp = generate_main("tests/component_tests/deep_sleep/test_deep_sleep1.yaml")

    assert "WakeCallback" not in main_cpp


def test_deep_sleep_run_duration_dictionary(generate_main):
    """
    When deep sleep is configured with dictionary run duration, it should be set.
    """
    main_cpp = generate_main("tests/component_tests/deep_sleep/test_deep_sleep2.yaml")

    assert (
        "deepsleep->set_run_duration(deep_sleep::WakeupCauseToRunDuration{\n"
        "    .default_cause = 10000,\n"
        "    .touch_cause = 10000,\n"
        "    .gpio_cause = 30000,\n"
        "});"
    ) in main_cpp


def test_deep_sleep_bk72xx_wakeup_pin_mode_at_both_levels_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """On BK72xx, wakeup_pin_mode at the top level and under the pin entry is an error."""
    set_core_config(PlatformFramework.BK72XX_ARDUINO)
    config = {
        CONF_WAKEUP_PIN: [
            {"pin": "GPIO12", deep_sleep.CONF_WAKEUP_PIN_MODE: "KEEP_AWAKE"}
        ],
        deep_sleep.CONF_WAKEUP_PIN_MODE: "INVERT_WAKEUP",
    }
    with pytest.raises(cv.Invalid, match="not both"):
        deep_sleep.validate_config(config)


def test_deep_sleep_bk72xx_top_level_wakeup_pin_mode_moved_onto_single_pin(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """On BK72xx, a top-level wakeup_pin_mode is moved onto the only pin entry."""
    set_core_config(PlatformFramework.BK72XX_ARDUINO)
    config = {
        CONF_WAKEUP_PIN: [{"pin": "GPIO12"}],
        deep_sleep.CONF_WAKEUP_PIN_MODE: "INVERT_WAKEUP",
    }
    result = deep_sleep.validate_config(config)

    assert deep_sleep.CONF_WAKEUP_PIN_MODE not in result
    assert (
        result[CONF_WAKEUP_PIN][0][deep_sleep.CONF_WAKEUP_PIN_MODE] == "INVERT_WAKEUP"
    )


def test_deep_sleep_empty_wakeup_pin_list_rejected() -> None:
    """An empty wakeup_pin list is rejected at validation instead of crashing codegen."""
    with pytest.raises(cv.Invalid, match="at least one entry"):
        deep_sleep.validate_wakeup_pin([])


def test_deep_sleep_bk72xx_wakeup_pin_mode_without_wakeup_pin_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """On BK72xx, a top-level wakeup_pin_mode with no wakeup_pin is rejected at validation."""
    set_core_config(PlatformFramework.BK72XX_ARDUINO)
    config = {deep_sleep.CONF_WAKEUP_PIN_MODE: "KEEP_AWAKE"}
    with pytest.raises(cv.Invalid, match="requires 'wakeup_pin'"):
        deep_sleep.CONFIG_SCHEMA(config)


def test_deep_sleep_esp32_wakeup_pin_mode_without_wakeup_pin_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """On ESP32 the same mode-only config is rejected too, instead of being silently dead."""
    set_core_config(PlatformFramework.ESP32_IDF)
    config = {deep_sleep.CONF_WAKEUP_PIN_MODE: "KEEP_AWAKE"}
    with pytest.raises(cv.Invalid, match="requires 'wakeup_pin'"):
        deep_sleep.CONFIG_SCHEMA(config)


@pytest.mark.parametrize(
    "platform", [PlatformFramework.ESP8266_ARDUINO, PlatformFramework.NRF52_ZEPHYR]
)
def test_deep_sleep_wakeup_pin_rejected_on_unsupported_platform(
    set_core_config: SetCoreConfigCallable, platform: PlatformFramework
) -> None:
    """wakeup_pin is rejected where the C++ component has no wakeup pin support."""
    set_core_config(platform)
    with pytest.raises(cv.Invalid, match="only available on"):
        deep_sleep.CONFIG_SCHEMA({CONF_WAKEUP_PIN: "GPIO4"})


def test_deep_sleep_esp32_multiple_wakeup_pins_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """ESP32 accepts only one wakeup_pin entry."""
    set_core_config(PlatformFramework.ESP32_IDF)
    config = {CONF_WAKEUP_PIN: [{"pin": "GPIO4"}, {"pin": "GPIO5"}]}
    with pytest.raises(cv.Invalid, match="ESP32 does not support multiple") as exc:
        deep_sleep.validate_config(config)
    assert exc.value.path == [CONF_WAKEUP_PIN]


def test_deep_sleep_bk72xx_global_wakeup_pin_mode_with_multiple_pins_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """On BK72xx, a top-level wakeup_pin_mode cannot be applied to several pins."""
    set_core_config(PlatformFramework.BK72XX_ARDUINO)
    config = {
        CONF_WAKEUP_PIN: [{"pin": "GPIO12"}, {"pin": "GPIO13"}],
        deep_sleep.CONF_WAKEUP_PIN_MODE: "KEEP_AWAKE",
    }
    with pytest.raises(cv.Invalid, match="define it per pin") as exc:
        deep_sleep.validate_config(config)
    assert exc.value.path == [deep_sleep.CONF_WAKEUP_PIN_MODE]


def test_deep_sleep_esp32_nested_wakeup_pin_mode(
    generate_main: Callable[[str | Path], str],
) -> None:
    """On ESP32, a wakeup_pin_mode nested under the pin entry is applied, not dropped."""
    main_cpp = generate_main(
        "tests/component_tests/deep_sleep/test_deep_sleep_nested_wakeup_pin_mode.yaml"
    )

    assert "deepsleep->set_wakeup_pin(" in main_cpp
    assert "deepsleep->set_wakeup_pin_mode(" in main_cpp
    assert "WAKEUP_PIN_MODE_KEEP_AWAKE" in main_cpp


def test_deep_sleep_esp32_wakeup_pin_mode_at_both_levels_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """On ESP32, wakeup_pin_mode at the top level and under the pin entry is an error."""
    set_core_config(PlatformFramework.ESP32_IDF)
    config = {
        CONF_WAKEUP_PIN: [
            {"pin": "GPIO4", deep_sleep.CONF_WAKEUP_PIN_MODE: "KEEP_AWAKE"}
        ],
        deep_sleep.CONF_WAKEUP_PIN_MODE: "INVERT_WAKEUP",
    }
    with pytest.raises(cv.Invalid, match="not both") as exc:
        deep_sleep.validate_config(config)
    assert exc.value.path == [CONF_WAKEUP_PIN, 0, deep_sleep.CONF_WAKEUP_PIN_MODE]


ENTER_YAML = "tests/component_tests/deep_sleep/test_deep_sleep_enter.yaml"


def test_deep_sleep_enter_without_duration(
    generate_main: Callable[[str | Path], str],
) -> None:
    """A bare deep_sleep.enter only begins a manual sleep with the configured duration."""
    main_cpp = generate_main(ENTER_YAML)

    assert (
        "static void esphome__applyaction_id__fn() {\n"
        "  ::deepsleep->begin_sleep(true);\n"
        "}\n"
    ) in main_cpp
    assert "new(applyaction_id) ApplyAction<esphome__applyaction_id__fn>();" in main_cpp
    assert "EnterDeepSleepAction" not in main_cpp


def test_deep_sleep_enter_constant_duration(
    generate_main: Callable[[str | Path], str],
) -> None:
    """A constant sleep_duration is set in milliseconds before the sleep begins."""
    main_cpp = generate_main(ENTER_YAML)

    assert (
        "static void esphome__applyaction_id_2__fn() {\n"
        "  ::deepsleep->set_sleep_duration(3600000);\n"
        "  ::deepsleep->begin_sleep(true);\n"
        "}\n"
    ) in main_cpp


def test_deep_sleep_enter_lambda_duration(
    generate_main: Callable[[str | Path], str],
) -> None:
    """A lambda sleep_duration is computed from the script parameters before the sleep begins."""
    main_cpp = generate_main(ENTER_YAML)

    assert re.search(
        r"static void esphome__applyaction_id_3__fn\("
        r"const std::remove_cvref_t<uint32_t> & seconds\) \{\n"
        r"  ::deepsleep->set_sleep_duration\(\[\]\(uint32_t seconds\) -> uint32_t \{\n"
        r"(?:    #line [^\n]*\n)?"
        r"    return seconds \* 1000;\n"
        r"(?:    // ESPHOME_LINE_DIRECTIVE_RESET\n)?"
        r"  \}\(seconds\)\);\n"
        r"  ::deepsleep->begin_sleep\(true\);\n"
        r"\}\n",
        main_cpp,
    )


@pytest.mark.parametrize(
    ("fn_id", "body"),
    [
        ("applyaction_id_4", "seconds *= 1000; return seconds;"),
        ("applyaction_id_5", "return seconds *= 1000;"),
    ],
)
def test_deep_sleep_enter_lambda_takes_args_by_value(
    generate_main: Callable[[str | Path], str], fn_id: str, body: str
) -> None:
    """The sleep_duration lambda gets the script parameters by value, so it may modify them.

    It is called rather than reduced, so even a single return modifies only its own copy.
    """
    main_cpp = generate_main(ENTER_YAML)

    assert re.search(
        r"static void esphome__"
        + fn_id
        + r"__fn\(const std::remove_cvref_t<uint32_t> & seconds\) \{\n"
        r"  ::deepsleep->set_sleep_duration\(\[\]\(uint32_t seconds\) -> uint32_t \{\n"
        r"(?:    #line [^\n]*\n)?    "
        + re.escape(body)
        + r"\n(?:    // ESPHOME_LINE_DIRECTIVE_RESET\n)?  \}\(seconds\)\);\n"
        r"  ::deepsleep->begin_sleep\(true\);\n\}\n",
        main_cpp,
    )


def test_deep_sleep_enter_until(
    generate_main: Callable[[str | Path], str],
) -> None:
    """The until and time_id keys set the wake time of day and the clock to read it from."""
    main_cpp = generate_main(ENTER_YAML)

    assert (
        "static void esphome__applyaction_id_6__fn() {\n"
        "  ::deepsleep->set_sleep_until(::sntp_time, 6, 30, 0);\n"
        "  ::deepsleep->begin_sleep(true);\n"
        "}\n"
    ) in main_cpp


def test_deep_sleep_enter_merges_with_adjacent_actions(
    generate_main: Callable[[str | Path], str],
) -> None:
    """deep_sleep.enter shares one generated function with the actions around it."""
    main_cpp = generate_main(ENTER_YAML)

    start = main_cpp.index(
        "static void esphome__applyaction_id_7__fn(const int & esphome__running) {"
    )
    body = main_cpp[start : main_cpp.index("\n}\n", start)]
    assert (
        body.index("::deepsleep->allow_deep_sleep();")
        < body.index("::deepsleep->begin_sleep(true);")
        < body.index("::deepsleep->prevent_deep_sleep();")
    )
    assert (
        "new(applyaction_id_7) ApplyRunAction<esphome__applyaction_id_7__fn>();"
        in main_cpp
    )


@pytest.mark.parametrize(
    "variant", [VARIANT_ESP32H2, VARIANT_ESP32H21, VARIANT_ESP32S31]
)
def test_deep_sleep_wakeup_pin_rejected_on_variant_without_pin_wakeup(
    set_core_config: SetCoreConfigCallable, variant: str
) -> None:
    """wakeup_pin is rejected on variants where it would be silently ignored."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32dev", KEY_VARIANT: variant},
    )
    with pytest.raises(cv.Invalid, match="Wakeup from 'wakeup_pin'"):
        deep_sleep.CONFIG_SCHEMA({CONF_WAKEUP_PIN: "GPIO4"})


@pytest.mark.parametrize(
    "variant", [VARIANT_ESP32C6, VARIANT_ESP32H4, VARIANT_ESP32H21]
)
def test_deep_sleep_touch_wakeup_rejected_on_variant_without_touch(
    set_core_config: SetCoreConfigCallable, variant: str
) -> None:
    """touch_wakeup is rejected on variants without touch wakeup support."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32dev", KEY_VARIANT: variant},
    )
    with pytest.raises(cv.Invalid, match="Wakeup from touch"):
        deep_sleep.CONFIG_SCHEMA({deep_sleep.CONF_TOUCH_WAKEUP: True})


def test_deep_sleep_touch_wakeup_accepted_on_esp32_p4(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """touch_wakeup is accepted on the ESP32-P4."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32dev", KEY_VARIANT: VARIANT_ESP32P4},
    )
    config = deep_sleep.CONFIG_SCHEMA({deep_sleep.CONF_TOUCH_WAKEUP: True})
    assert config[deep_sleep.CONF_TOUCH_WAKEUP] is True


@pytest.mark.parametrize("variant", [VARIANT_ESP32C2, VARIANT_ESP32C3])
def test_deep_sleep_ext1_wakeup_rejected_on_variant_without_ext1(
    set_core_config: SetCoreConfigCallable, variant: str
) -> None:
    """esp32_ext1_wakeup is rejected on variants without ext1 wakeup support."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32dev", KEY_VARIANT: variant},
    )
    config = {
        deep_sleep.CONF_ESP32_EXT1_WAKEUP: {"pins": ["GPIO2"], "mode": "ANY_HIGH"}
    }
    with pytest.raises(cv.Invalid, match="Wakeup from ext1"):
        deep_sleep.CONFIG_SCHEMA(config)


@pytest.mark.parametrize(
    ("config_file", "count"),
    [("test_deep_sleep_bk72xx_timer.yaml", 0), ("test_deep_sleep_bk72xx_pins.yaml", 2)],
)
def test_bk72xx_wakeup_pin_count(
    generate_main: Callable[[str | Path], str], config_file: str, count: int
) -> None:
    """The BK72xx wake-up pin list is sized to the configured pins."""
    main_cpp = generate_main(f"tests/component_tests/deep_sleep/{config_file}")
    defines = {define.name: define.value for define in CORE.defines}
    assert str(defines["DEEP_SLEEP_WAKEUP_PIN_COUNT"]) == str(count)
    assert main_cpp.count("deepsleep->add_wakeup_pin(") == count


def test_deep_sleep_esp32_gpio_wakeup_pins(
    generate_main: Callable[[str | Path], str],
) -> None:
    """ESP32 GPIO deep-sleep wakeup variants support multiple wakeup pins and per-pin on_wake."""
    main_cpp = generate_main(
        "tests/component_tests/deep_sleep/test_deep_sleep_esp32c3_pins.yaml"
    )
    defines = {define.name: define.value for define in CORE.defines}
    assert str(defines["DEEP_SLEEP_WAKEUP_PIN_COUNT"]) == "3"
    assert main_cpp.count("deepsleep->add_wakeup_pin(") == 3
    assert "WAKEUP_PIN_MODE_KEEP_AWAKE" in main_cpp
    assert "WAKEUP_PIN_MODE_IGNORE" in main_cpp

    for var, pin, text in (
        ("deep_sleep_gpiowakecallback_id", 2, "btn2"),
        ("deep_sleep_gpiowakecallback_id_2", 3, "btn3"),
    ):
        function = callback_function(main_cpp, var)
        assert (
            constructed(main_cpp, var)
            == f"deep_sleep::GpioWakeCallback<{function}, {PRIORITY_700_BITS}, {pin}>()"
        )
        assert text in function_body(main_cpp, function)
    # GPIO4 has no on_wake, so no callback is created for it
    assert len(re.findall(r"new\(\w+\) deep_sleep::GpioWakeCallback<", main_cpp)) == 2


def test_deep_sleep_esp32_gpio_wakeup_timer_only(
    generate_main: Callable[[str | Path], str],
) -> None:
    """Without wakeup pins on ESP32-C3, SlotList size is 0 and no add_wakeup_pin is generated."""
    main_cpp = generate_main(
        "tests/component_tests/deep_sleep/test_deep_sleep_esp32c3_timer.yaml"
    )
    defines = {define.name: define.value for define in CORE.defines}
    assert str(defines["DEEP_SLEEP_WAKEUP_PIN_COUNT"]) == "0"
    assert "add_wakeup_pin(" not in main_cpp
    assert "WakeCallback" not in main_cpp


def test_deep_sleep_esp32_gpio_wakeup_top_level_mode_moved_onto_single_pin(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """On ESP32-C3, a top-level wakeup_pin_mode is moved onto the single pin entry."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32-c3-devkitm-1", KEY_VARIANT: VARIANT_ESP32C3},
    )
    config = {
        CONF_WAKEUP_PIN: [{"pin": "GPIO2"}],
        deep_sleep.CONF_WAKEUP_PIN_MODE: "INVERT_WAKEUP",
    }
    result = deep_sleep.validate_config(config)

    assert deep_sleep.CONF_WAKEUP_PIN_MODE not in result
    assert (
        result[CONF_WAKEUP_PIN][0][deep_sleep.CONF_WAKEUP_PIN_MODE] == "INVERT_WAKEUP"
    )


def test_deep_sleep_esp32_gpio_wakeup_global_mode_with_multiple_pins_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """On ESP32-C3, a top-level wakeup_pin_mode cannot be applied to multiple pins."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32-c3-devkitm-1", KEY_VARIANT: VARIANT_ESP32C3},
    )
    config = {
        CONF_WAKEUP_PIN: [{"pin": "GPIO2"}, {"pin": "GPIO3"}],
        deep_sleep.CONF_WAKEUP_PIN_MODE: "KEEP_AWAKE",
    }
    with pytest.raises(cv.Invalid, match="define it per pin") as exc:
        deep_sleep.validate_config(config)
    assert exc.value.path == [deep_sleep.CONF_WAKEUP_PIN_MODE]


@pytest.mark.parametrize(
    "variant", [VARIANT_ESP32, VARIANT_ESP32S2, VARIANT_ESP32S3]
)
def test_deep_sleep_ext0_multiple_wakeup_pins_rejected(
    set_core_config: SetCoreConfigCallable, variant: str
) -> None:
    """EXT0-only ESP32 variants reject multiple wakeup_pin entries."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32dev", KEY_VARIANT: variant},
    )
    config = {CONF_WAKEUP_PIN: [{"pin": "GPIO4"}, {"pin": "GPIO5"}]}
    with pytest.raises(cv.Invalid, match="does not support multiple") as exc:
        deep_sleep.validate_config(config)
    assert exc.value.path == [CONF_WAKEUP_PIN]


@pytest.mark.parametrize(
    "variant", [VARIANT_ESP32, VARIANT_ESP32S2, VARIANT_ESP32S3]
)
def test_deep_sleep_wakeup_pin_on_wake_rejected_on_ext0_variants(
    set_core_config: SetCoreConfigCallable, variant: str
) -> None:
    """Per-pin on_wake under wakeup_pin is rejected on ext0-only variants."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32dev", KEY_VARIANT: variant},
    )
    config = {
        CONF_WAKEUP_PIN: [
            {"pin": "GPIO4", deep_sleep.CONF_ON_WAKE: [{"logger.log": "hi"}]}
        ]
    }
    with pytest.raises(cv.Invalid, match="Per-pin 'on_wake' under 'wakeup_pin'"):
        deep_sleep.CONFIG_SCHEMA(config)


def test_deep_sleep_wakeup_pin_on_wake_rejected_on_bk72xx() -> None:
    """Per-pin on_wake under wakeup_pin is rejected on BK72xx."""
    result = esphome_config.validate_config(
        {
            "esphome": {"name": "test"},
            "bk72xx": {"board": "cb2s"},
            "deep_sleep": {
                CONF_WAKEUP_PIN: [
                    {"pin": "P6", deep_sleep.CONF_ON_WAKE: [{"logger.log": "hi"}]}
                ]
            },
        },
        {},
    )
    assert any("only available on" in str(err) for err in result.errors)
