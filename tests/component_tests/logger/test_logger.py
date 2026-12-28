"""Tests for the logger component."""

import asyncio
from collections.abc import Callable
from pathlib import Path
import re
from unittest.mock import AsyncMock, MagicMock, patch

import pytest

from esphome.components.logger import (
    CONFIG_SCHEMA,
    FINAL_VALIDATE_SCHEMA,
    _validate_libretiny_uart_pins,
    configured_hardware_uart,
    request_console,
    request_tag_log_level,
    serial_hardware_uart,
    validate_printf,
    validate_task_log_buffer_alignment,
)
from esphome.config_validation import Invalid
from esphome.const import (
    CONF_ARGS,
    CONF_BAUD_RATE,
    CONF_FORMAT,
    CONF_HARDWARE_UART,
    CONF_LOGGER,
    PlatformFramework,
)
from esphome.core import CORE
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


def test_logger_pre_setup_before_other_components(generate_main):
    """Logger::pre_setup() must be called before any other component is created.

    Log functions call global_logger->log_vprintf_() without a null check,
    so global_logger must be set before anything can log.
    """
    main_cpp = generate_main("tests/component_tests/logger/test_logger.yaml")

    # Find the logger's pre_setup() call specifically
    logger_pre_setup = re.search(r"logger_logger->pre_setup\(\)", main_cpp)
    if logger_pre_setup is None:
        # Fall back to finding any logger-related pre_setup
        logger_pre_setup = re.search(r"logger\w*->pre_setup\(\)", main_cpp)
    assert logger_pre_setup is not None, (
        "Logger pre_setup() not found in generated code"
    )

    # Find all "new " allocations (component creation)
    new_allocations = list(re.finditer(r"\bnew [\w:]+", main_cpp))
    # Find all "new(" allocations (component creation) and combine them
    new_allocations.extend(re.finditer(r"\bnew\([^)]+\) [\w:]+", main_cpp))
    # Sort allocations by position in the file
    new_allocations.sort(key=lambda m: m.start())
    assert len(new_allocations) > 0, "No component allocations found"

    # Separate logger and non-logger allocations
    logger_allocs = [a for a in new_allocations if "logger" in a.group().lower()]
    non_logger_allocs = [
        a
        for a in new_allocations
        if "logger" not in a.group().lower()
        # Skip placement new for App
        and "(&App)" not in main_cpp[max(0, a.start() - 5) : a.start()]
    ]

    assert len(logger_allocs) > 0, (
        f"Logger allocation not found in: {[a.group() for a in new_allocations]}"
    )
    assert len(non_logger_allocs) > 0, (
        "No non-logger component allocations found — "
        "add a component to test_logger.yaml so the ordering check is meaningful"
    )

    # All non-logger allocations must appear after logger pre_setup()
    for alloc in non_logger_allocs:
        assert alloc.start() > logger_pre_setup.start(), (
            f"Component allocation '{alloc.group()}' at position {alloc.start()} "
            f"appears before logger pre_setup() at position {logger_pre_setup.start()}"
        )


def test_ram_log_strings_is_deprecated(
    generate_main: Callable[[str | Path], str],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """`false` is accepted but ignored: no RAM build flag, and a warning with the removal version."""
    generate_main("tests/component_tests/logger/test_logger_ram_log_strings.yaml")

    assert not any("STORE_LOG_STR" in flag for flag in CORE.build_flags)
    assert "esp8266_store_log_strings_in_flash: false' is ignored" in caplog.text
    assert "2027.4.0" in caplog.text


def test_flash_log_strings_default_does_not_warn(
    generate_main: Callable[[str | Path], str],
    caplog: pytest.LogCaptureFixture,
) -> None:
    generate_main("tests/component_tests/logger/test_logger.yaml")

    assert "esp8266_store_log_strings_in_flash" not in caplog.text


@pytest.mark.parametrize("value", [0, 640, 768, 32768])
def test_task_log_buffer_size_aligned_on_esp32(
    set_core_config: SetCoreConfigCallable, value: int
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    assert validate_task_log_buffer_alignment(value) == value


def test_task_log_buffer_size_unaligned_rejected_on_esp32(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    with pytest.raises(Invalid, match="multiple of 4"):
        validate_task_log_buffer_alignment(641)


def test_task_log_buffer_size_unaligned_allowed_on_libretiny(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.BK72XX_ARDUINO)
    assert validate_task_log_buffer_alignment(641) == 641


@pytest.mark.parametrize(
    ("config", "log_v2"),
    [
        pytest.param("test_logger_idf6_esp_idf.yaml", True, id="native"),
        pytest.param("test_logger_idf6_platformio.yaml", False, id="platformio"),
    ],
)
def test_log_v2_only_on_native_toolchain(
    generate_main: Callable[[str | Path], str],
    config: str,
    log_v2: bool,
) -> None:
    """PlatformIO links the bootloader with the app's build flags, so the wrap has no target there."""
    from esphome.components.esp32 import KEY_ESP32, KEY_SDKCONFIG_OPTIONS

    generate_main(f"tests/component_tests/logger/{config}")

    assert ("-Wl,--wrap=esp_log_format" in CORE.build_flags) is log_v2
    assert ("USE_ESP32_LOG_V2" in {d.name for d in CORE.defines}) is log_v2
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert ("CONFIG_LOG_VERSION_2" in sdkconfig) is log_v2


@pytest.mark.parametrize(
    ("config", "port", "zephyr_cdc_loop"),
    [
        pytest.param("test_logger.yaml", "UART0", False, id="esp8266_default"),
        pytest.param("test_logger_uart1.yaml", "UART1", False, id="esp8266_uart1"),
        pytest.param(
            "test_logger_uart0_swap.yaml", "UART0_SWAP", False, id="esp8266_uart0_swap"
        ),
        pytest.param(
            "test_logger_libretiny_default.yaml",
            "DEFAULT",
            False,
            id="libretiny_default",
        ),
        pytest.param(
            "test_logger_libretiny_uart0.yaml", "UART0", False, id="libretiny_uart0"
        ),
        pytest.param(
            "test_logger_rp2_usb_cdc.yaml", "USB_CDC", False, id="rp2_usb_cdc"
        ),
        pytest.param("test_logger_rp2_uart0.yaml", "UART0", False, id="rp2_uart0"),
        pytest.param(
            "test_logger_esp32_usb_cdc.yaml", "USB_CDC", False, id="esp32_usb_cdc"
        ),
        pytest.param(
            "test_logger_esp32_usb_serial_jtag.yaml",
            "USB_SERIAL_JTAG",
            False,
            id="esp32_usb_serial_jtag",
        ),
        pytest.param(
            "test_logger_nrf52_usb_cdc.yaml", "USB_CDC", True, id="nrf52_usb_cdc"
        ),
        # Zephyr polls the USB port only when it logs there
        pytest.param(
            "test_logger_nrf52_usb_cdc_no_serial.yaml",
            "USB_CDC",
            False,
            id="nrf52_no_serial",
        ),
    ],
)
def test_uart_selection_defines(
    generate_main: Callable[[str | Path], str],
    config: str,
    port: str,
    zephyr_cdc_loop: bool,
) -> None:
    """The chosen port is fixed at build time: one flag, its enum value and its dump_config name."""
    generate_main(f"tests/component_tests/logger/{config}")

    defines = {d.name: d.value for d in CORE.defines}
    prefix = "USE_LOGGER_UART_SELECTION_"
    assert {d.removeprefix(prefix) for d in defines if d.startswith(prefix)} == {port}
    assert (
        str(defines["ESPHOME_LOGGER_UART_SELECTION"])
        == f"logger::UART_SELECTION_{port}"
    )
    assert str(defines["ESPHOME_LOGGER_UART_NAME"]) == f'"{port}"'
    assert ("USE_LOGGER_ZEPHYR_CDC_LOOP" in defines) is zephyr_cdc_loop


def test_esp8266_without_serial_dumps_no_port(
    generate_main: Callable[[str | Path], str],
) -> None:
    """ESP8266 without serial logging keeps UART0 selected but never opens it."""
    generate_main("tests/component_tests/logger/test_logger_no_serial.yaml")

    defines = {d.name: d.value for d in CORE.defines}
    assert "USE_LOGGER_UART_SELECTION_UART0" in defines
    assert str(defines["ESPHOME_LOGGER_UART_NAME"]) == '"NONE"'


def test_log_listener_slots_count_every_listener(
    generate_main: Callable[[str | Path], str],
) -> None:
    """Two on_message triggers and the API each take a slot."""
    generate_main("tests/component_tests/logger/test_logger_listeners.yaml")

    assert (
        str({d.name: d.value for d in CORE.defines}["ESPHOME_LOG_MAX_LISTENERS"]) == "3"
    )


@pytest.mark.parametrize(
    ("board", "hardware_uart", "valid"),
    [
        pytest.param("bw15", "UART1", False, id="bw15_uart1_two_pin_choices"),
        pytest.param("bw15", "UART0", True, id="bw15_uart0"),
        pytest.param("bw15", "UART2", True, id="bw15_uart2"),
        pytest.param("bw15", "DEFAULT", True, id="bw15_default"),
        pytest.param("not-a-board", "UART1", True, id="unknown_board"),
        # bw12 has no UART1, which falls back to the default port
        pytest.param("bw12", "UART1", True, id="bw12_missing_port"),
    ],
)
def test_libretiny_uart_needs_default_pins(
    set_core_config: SetCoreConfigCallable,
    board: str,
    hardware_uart: str,
    valid: bool,
) -> None:
    """Opening a LibreTiny port with no default pins hangs at boot, so it is rejected."""
    from esphome.components import rtl87xx
    from esphome.components.libretiny.const import (
        KEY_BOARD,
        KEY_COMPONENT_DATA,
        KEY_LIBRETINY,
    )

    set_core_config(PlatformFramework.RTL87XX_ARDUINO)
    CORE.data[KEY_LIBRETINY] = {
        KEY_COMPONENT_DATA: rtl87xx.COMPONENT_DATA,
        KEY_BOARD: board,
    }
    if valid:
        _validate_libretiny_uart_pins(hardware_uart)
    else:
        with pytest.raises(Invalid, match="no default pins for UART1"):
            _validate_libretiny_uart_pins(hardware_uart)


@pytest.mark.parametrize(
    ("platform", "baud_rate", "valid"),
    [
        pytest.param(PlatformFramework.RTL87XX_ARDUINO, 115200, False, id="serial"),
        pytest.param(PlatformFramework.RTL87XX_ARDUINO, 0, True, id="no_serial"),
        pytest.param(
            PlatformFramework.ESP8266_ARDUINO, 115200, True, id="not_libretiny"
        ),
    ],
)
def test_final_validate_checks_libretiny_uart_pins(
    set_core_config: SetCoreConfigCallable,
    platform: PlatformFramework,
    baud_rate: int,
    valid: bool,
) -> None:
    """The pin check runs from final validation, only when serial logging is on."""
    from esphome.components import rtl87xx
    from esphome.components.libretiny.const import (
        KEY_BOARD,
        KEY_COMPONENT_DATA,
        KEY_LIBRETINY,
    )

    set_core_config(platform)
    CORE.data[KEY_LIBRETINY] = {
        KEY_COMPONENT_DATA: rtl87xx.COMPONENT_DATA,
        KEY_BOARD: "bw15",
    }
    config = {CONF_BAUD_RATE: baud_rate, CONF_HARDWARE_UART: "UART1"}
    if valid:
        FINAL_VALIDATE_SCHEMA(config)
    else:
        with pytest.raises(Invalid, match="no default pins for UART1"):
            FINAL_VALIDATE_SCHEMA(config)


@pytest.mark.parametrize(
    ("buffer_size", "level", "expected"),
    [
        (0, "NONE", "NONE"),
        (512, "ERROR", "ERROR"),
        (512, "WARN", "WARN"),
        (0, "INFO", "WARN"),
    ],
)
def test_implicit_boot_log_level_respects_global_level(
    set_core_config: SetCoreConfigCallable,
    buffer_size: int,
    level: str,
    expected: str,
) -> None:
    """The full schema supplies a usable default even when logging is disabled."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)
    config = CONFIG_SCHEMA({"level": level, "boot_log_buffer_size": buffer_size})
    assert config["boot_log_level"] == expected


@pytest.mark.parametrize(
    ("buffer_size", "level", "boot_level", "valid"),
    [
        (0, "NONE", "NONE", True),
        (512, "DEBUG", "INFO", True),
        (0, "ERROR", "WARN", False),
        (512, "WARN", "INFO", False),
    ],
)
def test_explicit_boot_log_level_is_preserved_or_rejected(
    set_core_config: SetCoreConfigCallable,
    buffer_size: int,
    level: str,
    boot_level: str,
    valid: bool,
) -> None:
    """An explicit level must still fit within the compiled global level."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)
    config = {
        "level": level,
        "boot_log_level": boot_level,
        "boot_log_buffer_size": buffer_size,
    }
    if valid:
        assert CONFIG_SCHEMA(config)["boot_log_level"] == boot_level
    else:
        with pytest.raises(Invalid, match="boot log level"):
            CONFIG_SCHEMA(config)


def test_default_global_and_boot_log_levels(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Omitting both options retains DEBUG logging and WARN boot capture."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)
    config = CONFIG_SCHEMA({})
    assert config["level"] == "DEBUG"
    assert config["boot_log_level"] == "WARN"


@pytest.mark.parametrize(
    ("logger_config", "expected"),
    [
        pytest.param({"level": "DEBUG", "logs": {}}, "WARN", id="not_set_by_user"),
        pytest.param(
            {"level": "DEBUG", "logs": {"lib": "DEBUG"}}, None, id="set_by_user"
        ),
        pytest.param(
            {"level": "WARN", "logs": {}}, None, id="logger_level_already_drops_it"
        ),
        pytest.param(
            {"level": "DEBUG", "initial_level": "ERROR", "logs": {}},
            "ERROR",
            id="capped_at_initial_level",
        ),
        pytest.param(None, None, id="no_logger"),
    ],
)
def test_request_tag_log_level(
    logger_config: dict | None, expected: str | None
) -> None:
    """A requested tag level is set unless the user sets the tag or the logger level drops it."""
    CORE.config = (
        {} if logger_config is None else {"logger": {"id": "log", **logger_config}}
    )
    log = MagicMock()
    with (
        patch("esphome.components.logger.cg.get_variable", AsyncMock(return_value=log)),
        patch("esphome.components.logger.cg.add") as add,
        patch("esphome.components.logger.cg.add_define") as add_define,
    ):
        asyncio.run(request_tag_log_level("lib", "WARN"))
    if expected is None:
        add.assert_not_called()
        add_define.assert_not_called()
        return
    add_define.assert_called_once_with("USE_LOGGER_RUNTIME_TAG_LEVELS")
    log.set_log_level.assert_called_once()
    tag, level = log.set_log_level.call_args.args
    assert tag == "lib"
    # MockObj's == builds a C++ expression, so compare the text
    assert str(level) == f"ESPHOME_LOG_LEVEL_{expected}"


@pytest.mark.parametrize(
    "sizes", [(128, 512), (512, 128)], ids=["growing", "shrinking"]
)
def test_request_console_emits_largest_size_once(sizes: tuple[int, int]) -> None:
    """Every caller's request is in before the FINAL job writes one define."""
    for size in sizes:
        request_console(size)
    CORE.flush_tasks()

    values = [
        str(d.value)
        for d in CORE.defines
        if d.name == "ESPHOME_LOGGER_CONSOLE_RX_BUFFER_SIZE"
    ]
    assert values == ["512"]
    with pytest.raises(ValueError, match="request_console"):
        request_console(1024)


@pytest.mark.parametrize(
    ("full_config", "serial", "configured"),
    [
        pytest.param({}, None, None, id="no_logger"),
        pytest.param(
            {CONF_LOGGER: {CONF_BAUD_RATE: 0, CONF_HARDWARE_UART: "UART1"}},
            None,
            "UART1",
            id="no_serial",
        ),
        pytest.param(
            {CONF_LOGGER: {CONF_BAUD_RATE: 115200, CONF_HARDWARE_UART: "UART1"}},
            "UART1",
            "UART1",
            id="serial",
        ),
    ],
)
def test_hardware_uart_helpers(
    set_core_config: SetCoreConfigCallable,
    full_config: dict[str, ConfigType],
    serial: str | None,
    configured: str | None,
) -> None:
    set_core_config(PlatformFramework.ESP8266_ARDUINO, full_config=full_config)
    assert serial_hardware_uart() == serial
    assert configured_hardware_uart() == configured


@pytest.mark.parametrize(
    ("fmt", "args"),
    [
        pytest.param("Battery at 100%% now", [], id="escape_space_word"),
        pytest.param("50%% off", [], id="escape_space_type_char"),
        pytest.param("100%%", [], id="escape_at_end"),
        pytest.param("Progress: %d%% (%s)", ["one", "two"], id="mixed"),
        pytest.param("%s%%", ["one"], id="trailing_escape"),
    ],
)
def test_validate_printf_counts_escapes_as_no_conversion(
    fmt: str, args: list[str]
) -> None:
    """An escaped %% is literal text, not a conversion."""
    config = {CONF_FORMAT: fmt, CONF_ARGS: args}
    assert validate_printf(config) is config


@pytest.mark.parametrize(
    ("fmt", "args"),
    [
        pytest.param("Value: %d", [], id="missing_arg"),
        pytest.param("Values: %s and %s", ["one"], id="too_few_args"),
    ],
)
def test_validate_printf_rejects_wrong_arg_counts(fmt: str, args: list[str]) -> None:
    """The conversion count still has to match the args."""
    with pytest.raises(Invalid):
        validate_printf({CONF_FORMAT: fmt, CONF_ARGS: args})
