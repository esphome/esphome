"""
Test ESP32 configuration
"""

import asyncio
from collections.abc import Callable
import logging
from pathlib import Path
import re
from typing import Any

import pytest

from esphome.components.const import CONF_HOLD_STATE
from esphome.components.esp32 import (
    _ESP_TLS_LINKING_COMPONENTS,
    DEFAULT_EXCLUDED_IDF_COMPONENTS,
    ESP32_FLASH_CHIPS,
    KEY_FATFS_REQUIRED,
    KEY_LIBC_NEWLIB,
    KEY_VFS_DIR_REQUIRED,
    KEY_VFS_SELECT_REQUIRED,
    KEY_VFS_TERMIOS_REQUIRED,
    MBEDTLS_NON_P256_CURVE_OPTIONS,
    MBEDTLS_RARE_TLS_CURVE_OPTIONS,
    MBEDTLS_RSA_OPTIONS,
    MBEDTLS_TLS_EXTRA_OPTIONS,
    MBEDTLS_UNUSED_CIPHER_MODE_OPTIONS,
    PSA_USER_CONFIG_SOURCE,
    VARIANT_ESP32,
    VARIANTS,
    XTENSA_VARIANTS,
    MbedtlsSdkconfigData,
    NetworkSdkconfigData,
    RawSdkconfigValue,
    _ota_downgrade_protection_errors,
    _reconcile_mbedtls_sdkconfig,
    _reconcile_network_sdkconfig,
    _reconcile_unused_idf_features,
    _reconcile_vfs_fatfs_sdkconfig,
    _trim_picolibc_task_stacks,
    _user_sdkconfig_wants_tls,
    allow_insecure_tls,
    idf_private_headers_cmake,
    idf_version,
    request_psa_persistent_key_slots,
    require_fatfs,
    require_idf_version,
    require_mbedtls_curve25519,
    uses_picolibc,
    uses_riscv_picolibc,
)
from esphome.components.esp32.boards import BOARDS, STANDARD_BOARDS
from esphome.components.esp32.const import (
    KEY_BOARD,
    KEY_ESP32,
    KEY_EXCLUDE_COMPONENTS,
    KEY_IDF_VERSION,
    KEY_MBEDTLS_SDKCONFIG,
    KEY_NETWORK_SDKCONFIG,
    KEY_SDKCONFIG_OPTIONS,
    KEY_VARIANT,
    VARIANT_ESP32C2,
    VARIANT_ESP32C3,
    VARIANT_ESP32C5,
    VARIANT_ESP32C6,
    VARIANT_ESP32C61,
    VARIANT_ESP32H2,
    VARIANT_ESP32H4,
    VARIANT_ESP32H21,
    VARIANT_ESP32P4,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
)
from esphome.components.esp32.gpio import validate_gpio_pin, validate_supports
import esphome.config_validation as cv
from esphome.const import (
    CONF_ESPHOME,
    CONF_IGNORE_PIN_VALIDATION_ERROR,
    CONF_INPUT,
    CONF_MODE,
    CONF_NUMBER,
    CONF_OPEN_DRAIN,
    CONF_OUTPUT,
    CONF_PULLDOWN,
    CONF_PULLUP,
    PlatformFramework,
    Toolchain,
)
from esphome.core import CORE
from esphome.helpers import path_define_flag
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


def test_esp32_config(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)

    from esphome.components.esp32 import CONFIG_SCHEMA, VARIANT_FRIENDLY

    # Example ESP32 configuration
    config = {
        "board": "esp32dev",
        "variant": VARIANT_ESP32,
        "cpu_frequency": "240MHz",
        "flash_size": "4MB",
        "framework": {
            "type": "esp-idf",
        },
    }

    # Check if the variant is valid
    config = CONFIG_SCHEMA(config)
    assert config["variant"] == VARIANT_ESP32

    # Check that defining a variant sets the board name correctly.
    # Run under the ESP-IDF toolchain so variants without an entry in
    # STANDARD_BOARDS (S31, H4, H21) still derive a board name from
    # VARIANT_FRIENDLY rather than failing with cv.Invalid. CORE.toolchain
    # gets pinned by the first CONFIG_SCHEMA() call above (via
    # _resolve_toolchain) and that pinned value wins over the dict's
    # CONF_TOOLCHAIN, so clear it between iterations to mirror a fresh
    # config run.
    for variant in VARIANTS:
        CORE.toolchain = None
        config = CONFIG_SCHEMA(
            {
                "variant": variant,
                "toolchain": Toolchain.ESP_IDF.value,
            }
        )
        assert VARIANT_FRIENDLY[variant].lower() in config["board"]


@pytest.mark.parametrize("variant", sorted(STANDARD_BOARDS))
def test_platformio_default_board(
    variant: str, set_core_config: SetCoreConfigCallable
) -> None:
    """With PlatformIO, a variant alone selects a default board that has a board file."""
    set_core_config(PlatformFramework.ESP32_IDF)

    from esphome.components.esp32 import CONFIG_SCHEMA

    config = CONFIG_SCHEMA(
        {"variant": variant, "toolchain": Toolchain.PLATFORMIO.value}
    )

    assert config["board"] == STANDARD_BOARDS[variant]
    assert BOARDS[config["board"]][KEY_VARIANT] == variant


@pytest.mark.parametrize(
    (
        "sdkconfig_options",
        "cpu_frequency",
        "expected_frequency",
        "warns",
        "variant",
        "framework_type",
    ),
    [
        pytest.param(
            {
                "CONFIG_ESP32_DEFAULT_CPU_FREQ_160": "y",
                "CONFIG_ESP32_DEFAULT_CPU_FREQ_MHZ": "160",
            },
            None,
            "160MHZ",
            True,
            VARIANT_ESP32,
            "esp-idf",
            id="legacy-frequency-options-with-default",
        ),
        pytest.param(
            {"CONFIG_ESP32_DEFAULT_CPU_FREQ_160": "y"},
            "160MHz",
            "160MHZ",
            False,
            VARIANT_ESP32,
            "esp-idf",
            id="explicit-cpu-frequency",
        ),
        pytest.param(
            {"CONFIG_ESP32_DEFAULT_CPU_FREQ_MHZ": "160"},
            None,
            "160MHZ",
            True,
            VARIANT_ESP32,
            "esp-idf",
            id="legacy-scalar-frequency",
        ),
        pytest.param(
            {"CONFIG_ESP32_DEFAULT_CPU_FREQ_160": "y"},
            None,
            "160MHZ",
            True,
            VARIANT_ESP32,
            "esp-idf",
            id="legacy-frequency-choice",
        ),
        pytest.param(
            {"CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_160": "y"},
            None,
            "160MHZ",
            True,
            VARIANT_ESP32,
            "esp-idf",
            id="current-idf-frequency-choice",
        ),
        pytest.param(
            {"CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_160": "n"},
            None,
            "240MHZ",
            False,
            VARIANT_ESP32,
            "esp-idf",
            id="disabled-frequency-choice",
        ),
        pytest.param(
            {"CONFIG_ESP32_DEFAULT_CPU_FREQ_MHZ_240": "n"},
            "240MHz",
            "240MHZ",
            False,
            VARIANT_ESP32,
            "esp-idf",
            id="ignore-unrecognized-legacy-disabled-choice",
        ),
        pytest.param(
            {"CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ": "160"},
            None,
            "160MHZ",
            True,
            VARIANT_ESP32C3,
            "esp-idf",
            id="current-scalar-frequency",
        ),
        pytest.param(
            {"CONFIG_ESP32S2_DEFAULT_CPU_FREQ_MHZ": "160"},
            None,
            "160MHZ",
            True,
            VARIANT_ESP32S2,
            "esp-idf",
            id="s2-legacy-scalar-frequency",
        ),
        pytest.param(
            {"CONFIG_ESP32S3_DEFAULT_CPU_FREQ_160": "y"},
            None,
            "160MHZ",
            True,
            VARIANT_ESP32S3,
            "esp-idf",
            id="s3-legacy-choice-frequency",
        ),
        pytest.param(
            {"CONFIG_ESP32C3_DEFAULT_CPU_FREQ_80": "y"},
            None,
            "80MHZ",
            True,
            VARIANT_ESP32C3,
            "esp-idf",
            id="c3-legacy-choice-frequency",
        ),
        pytest.param(
            {"CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ": "160"},
            None,
            "160MHZ",
            True,
            VARIANT_ESP32,
            "arduino",
            id="arduino-framework-current-scalar-frequency",
        ),
    ],
)
def test_sdkconfig_cpu_frequency_is_honored(
    set_core_config: SetCoreConfigCallable,
    caplog: pytest.LogCaptureFixture,
    sdkconfig_options: dict[str, str],
    cpu_frequency: str | None,
    expected_frequency: str,
    warns: bool,
    variant: str,
    framework_type: str,
) -> None:
    """SDK config frequency settings are honored and recommend the native config key."""
    platform_framework = (
        PlatformFramework.ESP32_ARDUINO
        if framework_type == "arduino"
        else PlatformFramework.ESP32_IDF
    )
    set_core_config(platform_framework)
    from esphome.components.esp32 import CONFIG_SCHEMA

    config: dict[str, Any] = {
        "variant": variant,
        "framework": {
            "type": framework_type,
            "sdkconfig_options": sdkconfig_options,
        },
    }
    if cpu_frequency is not None:
        config["cpu_frequency"] = cpu_frequency

    with caplog.at_level(logging.WARNING):
        config = CONFIG_SCHEMA(config)

    assert ("CPU frequency setting" in caplog.text) is warns
    assert config["cpu_frequency"] == expected_frequency


@pytest.mark.parametrize(
    ("variant", "cpu_frequency", "sdkconfig_options", "error_match"),
    [
        pytest.param(
            VARIANT_ESP32C3,
            None,
            {"CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ": "fast"},
            "must be an integer MHz value",
            id="integer-option-not-a-number",
        ),
        pytest.param(
            VARIANT_ESP32C3,
            None,
            {"CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240": "y"},
            "ESP32C3 does not support",
            id="unsupported-frequency",
        ),
        pytest.param(
            VARIANT_ESP32C3,
            None,
            {"CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_160": "yes"},
            "must be y or n",
            id="choice-option-not-y-or-n",
        ),
        pytest.param(
            VARIANT_ESP32C3,
            None,
            {
                "CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_160": "y",
                "CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240": "y",
            },
            r"conflicting CPU frequencies \(160MHz, 240MHz\)",
            id="two-frequencies-selected",
        ),
        pytest.param(
            VARIANT_ESP32,
            "160MHz",
            {"CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240": "y"},
            "conflicts with sdkconfig_options",
            id="conflicts-with-explicit-value",
        ),
        pytest.param(
            VARIANT_ESP32,
            None,
            {"CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240": "n"},
            "disables the selected CPU frequency",
            id="default-frequency-disabled",
        ),
        pytest.param(
            VARIANT_ESP32,
            "160MHz",
            {"CONFIG_ESP32_DEFAULT_CPU_FREQ_160": "n"},
            "disables the selected CPU frequency",
            id="explicit-frequency-disabled-by-legacy-option",
        ),
    ],
)
def test_sdkconfig_cpu_frequency_errors(
    set_core_config: SetCoreConfigCallable,
    variant: str,
    cpu_frequency: str | None,
    sdkconfig_options: dict[str, str],
    error_match: str,
) -> None:
    """Bad, conflicting or disabled sdkconfig frequencies fail at validation."""
    set_core_config(PlatformFramework.ESP32_IDF)
    from esphome.components.esp32 import CONFIG_SCHEMA

    config: dict[str, Any] = {
        "variant": variant,
        "framework": {"type": "esp-idf", "sdkconfig_options": sdkconfig_options},
    }
    if cpu_frequency is not None:
        config["cpu_frequency"] = cpu_frequency

    with pytest.raises(cv.Invalid, match=error_match) as exc_info:
        CONFIG_SCHEMA(config)
    assert exc_info.value.path == ["framework", "sdkconfig_options"]


@pytest.mark.parametrize("watchdog_timeout", ["0s", "5s", "60s"])
def test_esp32_watchdog_timeout_valid(
    set_core_config: SetCoreConfigCallable, watchdog_timeout: str
) -> None:
    """0 disables the task watchdog; otherwise 5 to 60 seconds."""
    set_core_config(PlatformFramework.ESP32_IDF)
    from esphome.components.esp32 import CONFIG_SCHEMA

    CONFIG_SCHEMA({"variant": VARIANT_ESP32, "watchdog_timeout": watchdog_timeout})


@pytest.mark.parametrize(
    ("watchdog_timeout", "sdkconfig_options", "expected_ms"),
    [
        ("5s", {}, 5000),
        ("12s", {}, 12000),
        ("0s", {}, 0),
        # The user's sdkconfig option is written last, so the firmware gets that timeout
        ("5s", {"CONFIG_ESP_TASK_WDT_TIMEOUT_S": "30"}, 30000),
        # watchdog_timeout: 0s turns the task watchdog off, a timeout option does not turn it on
        ("0s", {"CONFIG_ESP_TASK_WDT_TIMEOUT_S": "30"}, 0),
    ],
)
def test_effective_task_wdt_timeout_ms(
    set_core_config: SetCoreConfigCallable,
    watchdog_timeout: str,
    sdkconfig_options: dict[str, str],
    expected_ms: int,
) -> None:
    """The recorded timeout is the one the firmware is built with."""
    set_core_config(PlatformFramework.ESP32_IDF)
    from esphome.components.esp32 import CONFIG_SCHEMA, effective_task_wdt_timeout_ms

    CONFIG_SCHEMA(
        {
            "variant": VARIANT_ESP32,
            "watchdog_timeout": watchdog_timeout,
            "framework": {"type": "esp-idf", "sdkconfig_options": sdkconfig_options},
        }
    )
    assert effective_task_wdt_timeout_ms() == expected_ms


@pytest.mark.parametrize(
    ("watchdog_timeout", "sdkconfig_options", "min_ms", "expected_ms"),
    [
        # Rounded up to whole seconds
        ("5s", {}, 21250, 22000),
        ("30s", {}, 21250, 30000),
        ("5s", {}, 90000, 60000),
        ("0s", {}, 21250, 0),
        # A timeout set through sdkconfig_options is the user's choice
        ("5s", {"CONFIG_ESP_TASK_WDT_TIMEOUT_S": "10"}, 21250, 10000),
    ],
)
def test_raise_task_wdt_timeout_ms(
    set_core_config: SetCoreConfigCallable,
    watchdog_timeout: str,
    sdkconfig_options: dict[str, str],
    min_ms: int,
    expected_ms: int,
) -> None:
    """A component can only raise an enabled watchdog, up to the 60 s limit."""
    set_core_config(PlatformFramework.ESP32_IDF)
    from esphome.components.esp32 import (
        CONFIG_SCHEMA,
        effective_task_wdt_timeout_ms,
        raise_task_wdt_timeout_ms,
    )

    CONFIG_SCHEMA(
        {
            "variant": VARIANT_ESP32,
            "watchdog_timeout": watchdog_timeout,
            "framework": {"type": "esp-idf", "sdkconfig_options": sdkconfig_options},
        }
    )
    raise_task_wdt_timeout_ms(min_ms)
    assert effective_task_wdt_timeout_ms() == expected_ms


@pytest.mark.parametrize(
    ("advanced", "sdkconfig_options", "expected"),
    [
        ({}, {}, True),
        ({"enable_lwip_tcpip_core_locking": True}, {}, True),
        ({"enable_lwip_tcpip_core_locking": False}, {}, False),
        ({}, {"CONFIG_LWIP_TCPIP_CORE_LOCKING": "n"}, False),
        (
            {"enable_lwip_tcpip_core_locking": False},
            {"CONFIG_LWIP_TCPIP_CORE_LOCKING": "y"},
            True,
        ),
    ],
)
def test_lwip_tcpip_core_locking_enabled(
    set_core_config: SetCoreConfigCallable,
    advanced: dict[str, bool],
    sdkconfig_options: dict[str, str],
    expected: bool,
) -> None:
    """The helper reports the option, on by default, and a user sdkconfig value wins."""
    set_core_config(PlatformFramework.ESP32_IDF)
    from esphome.components.esp32 import CONFIG_SCHEMA, lwip_tcpip_core_locking_enabled

    CONFIG_SCHEMA(
        {
            "variant": VARIANT_ESP32,
            "framework": {
                "type": "esp-idf",
                "advanced": advanced,
                "sdkconfig_options": sdkconfig_options,
            },
        }
    )
    assert lwip_tcpip_core_locking_enabled() is expected


@pytest.mark.parametrize(
    ("watchdog_timeout", "override"),
    [("5s", "5"), ("5s", "30"), ("5s", "60"), ("0s", "3")],
)
def test_task_wdt_sdkconfig_override_accepted(
    set_core_config: SetCoreConfigCallable, watchdog_timeout: str, override: str
) -> None:
    """An override from 5 to 60 s passes, and a disabled watchdog ignores the option."""
    set_core_config(PlatformFramework.ESP32_IDF, full_config={CONF_ESPHOME: {}})
    from esphome.components.esp32 import CONFIG_SCHEMA, FINAL_VALIDATE_SCHEMA

    FINAL_VALIDATE_SCHEMA(
        CONFIG_SCHEMA(
            {
                "variant": VARIANT_ESP32,
                "watchdog_timeout": watchdog_timeout,
                "framework": {
                    "type": "esp-idf",
                    "sdkconfig_options": {"CONFIG_ESP_TASK_WDT_TIMEOUT_S": override},
                },
            }
        )
    )


@pytest.mark.parametrize("watchdog_timeout", ["1s", "4s", "61s"])
def test_esp32_watchdog_timeout_invalid(
    set_core_config: SetCoreConfigCallable, watchdog_timeout: str
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    from esphome.components.esp32 import CONFIG_SCHEMA

    with pytest.raises(cv.Invalid, match="must be 0s"):
        CONFIG_SCHEMA({"variant": VARIANT_ESP32, "watchdog_timeout": watchdog_timeout})


@pytest.mark.parametrize(
    ("config_toolchain", "expected"),
    [
        # No `toolchain:` set -> the new default for esp32.
        (None, Toolchain.ESP_IDF),
        # An explicit `toolchain:` still wins over the default.
        (Toolchain.PLATFORMIO.value, Toolchain.PLATFORMIO),
        (Toolchain.ESP_IDF.value, Toolchain.ESP_IDF),
    ],
)
def test_esp32_default_toolchain_is_esp_idf(
    set_core_config: SetCoreConfigCallable,
    config_toolchain: str | None,
    expected: Toolchain,
) -> None:
    """With no `toolchain:` set (and nothing pinned via the CLI), esp32 resolves
    to the ESP-IDF toolchain; an explicit `toolchain:` still wins."""
    set_core_config(PlatformFramework.ESP32_IDF)

    from esphome.components.esp32 import CONFIG_SCHEMA

    # Fresh run: no --toolchain CLI and no prior config pinned CORE.toolchain.
    CORE.toolchain = None
    config: dict[str, Any] = {"variant": VARIANT_ESP32}
    if config_toolchain is not None:
        config["toolchain"] = config_toolchain

    CONFIG_SCHEMA(config)

    assert CORE.toolchain == expected


@pytest.mark.parametrize(
    "config_toolchain",
    [Toolchain.SDK_NRF.value, "nonsense"],
)
def test_esp32_rejects_unsupported_toolchains(
    set_core_config: SetCoreConfigCallable,
    config_toolchain: str,
) -> None:
    """Toolchains esp32 does not support are rejected at validation time."""
    set_core_config(PlatformFramework.ESP32_IDF)

    from esphome.components.esp32 import CONFIG_SCHEMA

    CORE.toolchain = None
    with pytest.raises(cv.Invalid, match="Unknown value"):
        CONFIG_SCHEMA({"variant": VARIANT_ESP32, "toolchain": config_toolchain})


def test_esp32_rejects_unsupported_cli_toolchain(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """A --toolchain the platform cannot serve fails instead of silently
    building with PlatformIO (the CLI path bypasses the YAML validator)."""
    set_core_config(PlatformFramework.ESP32_IDF)

    from esphome.components.esp32 import CONFIG_SCHEMA

    CORE.toolchain = Toolchain.ARDUINO
    with pytest.raises(cv.Invalid, match="Unsupported toolchain 'arduino'"):
        CONFIG_SCHEMA({"variant": VARIANT_ESP32})


@pytest.mark.parametrize(
    ("config", "error_match"),
    [
        pytest.param(
            {"flash_size": "4MB"},
            r"This board is unknown, if you are sure you want to compile with this board selection, override with option 'variant' @ data\['board'\]",
            id="unknown_board_config",
        ),
        pytest.param(
            {"variant": "esp32xx"},
            r"Unknown value 'ESP32XX', did you mean 'ESP32', 'ESP32S3', 'ESP32S2'\? for dictionary value @ data\['variant'\]",
            id="unknown_variant_config",
        ),
        pytest.param(
            {"variant": "esp32s3", "board": "esp32dev"},
            r"Option 'variant' does not match selected board. @ data\['variant'\]",
            id="mismatched_board_variant_config",
        ),
        pytest.param(
            {"variant": "esp32h4", "toolchain": Toolchain.PLATFORMIO.value},
            r"No default board is known for ESP32H4\. Please specify the `board:` option explicitly\. @ data\['variant'\]",
            id="variant_without_default_board_requires_explicit_board_under_platformio",
        ),
        pytest.param(
            {
                "variant": "esp32c3",
                "framework": {
                    "type": "esp-idf",
                    "advanced": {"execute_from_psram": True},
                },
            },
            r"'execute_from_psram' is not available on this esp32 variant @ data\['framework'\]\['advanced'\]\['execute_from_psram'\]",
            id="execute_from_psram_invalid_for_variant_config",
        ),
        pytest.param(
            {
                "variant": "esp32s3",
                "framework": {
                    "type": "esp-idf",
                    "advanced": {"execute_from_psram": True},
                },
            },
            r"'execute_from_psram' requires PSRAM to be configured; add a 'psram:' block or turn off execute_from_psram @ data\['framework'\]\['advanced'\]\['execute_from_psram'\]",
            id="execute_from_psram_requires_psram_s3_config",
        ),
        pytest.param(
            {
                "variant": "esp32p4",
                "framework": {
                    "type": "esp-idf",
                    "advanced": {"execute_from_psram": True},
                },
            },
            r"'execute_from_psram' requires PSRAM to be configured; add a 'psram:' block or turn off execute_from_psram @ data\['framework'\]\['advanced'\]\['execute_from_psram'\]",
            id="execute_from_psram_requires_psram_p4_config",
        ),
        pytest.param(
            {
                "variant": "esp32s31",
                "board": "esp32-s31-devkitc",
                "framework": {
                    "type": "esp-idf",
                    "advanced": {"execute_from_psram": True},
                },
            },
            r"'execute_from_psram' requires PSRAM to be configured; add a 'psram:' block or turn off execute_from_psram @ data\['framework'\]\['advanced'\]\['execute_from_psram'\]",
            id="execute_from_psram_requires_psram_s31_config",
        ),
        pytest.param(
            {
                "variant": "esp32s3",
                "framework": {
                    "type": "esp-idf",
                    "advanced": {"ignore_efuse_mac_crc": True},
                },
            },
            r"'ignore_efuse_mac_crc' is not supported on ESP32S3 @ data\['framework'\]\['advanced'\]\['ignore_efuse_mac_crc'\]",
            id="ignore_efuse_mac_crc_only_on_esp32",
        ),
        pytest.param(
            {
                "variant": "esp32",
                "board": "esp32dev",
                "framework": {
                    "type": "esp-idf",
                    "advanced": {"nvs_encryption": {"key_id": 0}},
                },
            },
            r"NVS encryption \(HMAC scheme\) is not supported on ESP32 .* @ data\['framework'\]\['advanced'\]\['nvs_encryption'\]",
            id="nvs_encryption_unsupported_on_esp32",
        ),
        pytest.param(
            {
                "variant": "esp32s3",
                "framework": {
                    "type": "esp-idf",
                    "advanced": {"nvs_encryption": {"key_id": 6}},
                },
            },
            r"value must be at most 5 .* @ data\['framework'\]\['advanced'\]\['nvs_encryption'\]\['key_id'\]",
            id="nvs_encryption_key_id_out_of_range",
        ),
        pytest.param(
            {
                "variant": "esp32s3",
                "framework": {
                    "type": "esp-idf",
                    "advanced": {"nvs_encryption": {"key_id": 0}},
                    "sdkconfig_options": {"CONFIG_NVS_ENCRYPTION": "n"},
                },
            },
            r"'nvs_encryption' cannot be used with 'CONFIG_NVS_ENCRYPTION' turned off in 'sdkconfig_options' @ data\['framework'\]\['sdkconfig_options'\]",
            id="nvs_encryption_turned_off_in_sdkconfig",
        ),
        pytest.param(
            {
                "variant": "esp32",
                "board": "esp32dev",
                "framework": {
                    "type": "esp-idf",
                    "advanced": {"flash_chip": "mxic_opi"},
                },
            },
            r"'flash_chip: mxic_opi' is only supported on ESP32S3 @ data\['framework'\]\['advanced'\]\['flash_chip'\]",
            id="flash_chip_mxic_opi_only_on_s3",
        ),
        pytest.param(
            {
                "variant": "esp32s3",
                "flash_mode": "opi",
                "framework": {
                    "type": "esp-idf",
                    "advanced": {"flash_chip": "gd"},
                },
            },
            r"'flash_chip: gd' does not match 'flash_mode: opi'; octal flash uses mxic_opi @ data\['framework'\]\['advanced'\]\['flash_chip'\]",
            id="flash_chip_must_match_opi_mode",
        ),
        pytest.param(
            {
                "variant": "esp32s3",
                "framework": {
                    "type": "esp-idf",
                    "advanced": {"flash_chip": "mxic_opi"},
                },
            },
            r"'flash_chip: mxic_opi' requires 'flash_mode: opi' @ data\['framework'\]\['advanced'\]\['flash_chip'\]",
            id="flash_chip_mxic_opi_requires_opi_mode",
        ),
        pytest.param(
            {
                "variant": "esp32",
                "framework": {
                    "type": "esp-idf",
                    "sdkconfig_options": {"CONFIG_ESP_TASK_WDT_TIMEOUT_S": "3"},
                },
            },
            r"'CONFIG_ESP_TASK_WDT_TIMEOUT_S' must be between 5 and 60 seconds @ data\['framework'\]\['sdkconfig_options'\]",
            id="task_wdt_sdkconfig_override_below_5s",
        ),
        pytest.param(
            {
                "variant": "esp32",
                "framework": {
                    "type": "esp-idf",
                    "sdkconfig_options": {"CONFIG_ESP_TASK_WDT_TIMEOUT_S": "120"},
                },
            },
            r"'CONFIG_ESP_TASK_WDT_TIMEOUT_S' must be between 5 and 60 seconds @ data\['framework'\]\['sdkconfig_options'\]",
            id="task_wdt_sdkconfig_override_above_60s",
        ),
        pytest.param(
            {
                "variant": "esp32",
                "framework": {
                    "type": "esp-idf",
                    "sdkconfig_options": {"CONFIG_ESP_TASK_WDT_TIMEOUT_S": "10s"},
                },
            },
            r"'CONFIG_ESP_TASK_WDT_TIMEOUT_S' must be a whole number of seconds @ data\['framework'\]\['sdkconfig_options'\]\['CONFIG_ESP_TASK_WDT_TIMEOUT_S'\]",
            id="task_wdt_sdkconfig_override_not_a_number",
        ),
        pytest.param(
            {
                "variant": "esp32",
                "framework": {
                    "type": "esp-idf",
                    # Written to sdkconfig as is, where Kconfig ignores a quoted number
                    "sdkconfig_options": {"CONFIG_ESP_TASK_WDT_TIMEOUT_S": '"30"'},
                },
            },
            r"'CONFIG_ESP_TASK_WDT_TIMEOUT_S' must be a whole number of seconds @ data\['framework'\]\['sdkconfig_options'\]\['CONFIG_ESP_TASK_WDT_TIMEOUT_S'\]",
            id="task_wdt_sdkconfig_override_quoted",
        ),
        pytest.param(
            {
                "variant": "esp32",
                "board": "esp32dev",
                "flash_mode": "opi",
                "framework": {"type": "esp-idf"},
            },
            r"'flash_mode: opi' is only supported on ESP32S3 @ data\['flash_mode'\]",
            id="flash_mode_opi_only_on_s3",
        ),
    ],
)
def test_esp32_configuration_errors(
    config: Any,
    error_match: str,
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, full_config={CONF_ESPHOME: {}})
    """Test detection of invalid configuration."""
    from esphome.components.esp32 import CONFIG_SCHEMA, FINAL_VALIDATE_SCHEMA

    with pytest.raises(cv.Invalid, match=error_match):
        FINAL_VALIDATE_SCHEMA(CONFIG_SCHEMA(config))


def test_nvs_encryption_migrate_plaintext_rejected_on_arduino(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Arduino starts NVS before the migration could copy the plaintext."""
    set_core_config(PlatformFramework.ESP32_ARDUINO, full_config={CONF_ESPHOME: {}})
    from esphome.components.esp32 import CONFIG_SCHEMA, FINAL_VALIDATE_SCHEMA

    config = {
        "variant": "esp32s3",
        "framework": {
            "type": "arduino",
            "advanced": {"nvs_encryption": {"key_id": 0, "migrate_plaintext": True}},
        },
    }
    with pytest.raises(
        cv.Invalid,
        match=r"'migrate_plaintext' is not supported with the Arduino framework",
    ):
        FINAL_VALIDATE_SCHEMA(CONFIG_SCHEMA(config))


@pytest.mark.parametrize("variant", [VARIANT_ESP32H4, VARIANT_ESP32S31])
@pytest.mark.parametrize(
    ("version", "accepted"),
    [
        pytest.param("5.5.4", False, id="idf_5_5_4_rejected"),
        pytest.param("6.0.1", False, id="idf_6_0_1_rejected"),
        pytest.param("6.1.0", True, id="idf_6_1_0_accepted"),
        pytest.param("6.1.1", True, id="idf_6_1_1_accepted"),
    ],
)
def test_variant_minimum_idf_version(
    variant: str,
    version: str,
    accepted: bool,
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    from esphome.components.esp32 import CONFIG_SCHEMA, VARIANT_FRIENDLY

    config = {"variant": variant, "framework": {"type": "esp-idf", "version": version}}
    if accepted:
        assert CONFIG_SCHEMA(config)["variant"] == variant
        return
    with pytest.raises(
        cv.Invalid,
        match=re.escape(
            f"{VARIANT_FRIENDLY[variant]} requires ESP-IDF 6.1.0 or newer, got {version} "
            "@ data['framework']['version']"
        ),
    ):
        CONFIG_SCHEMA(config)


@pytest.mark.parametrize(
    ("config_file", "reincluded"),
    [
        pytest.param(
            "exclusion_reincludes.yaml",
            ("esp_driver_i2c", "esp_driver_ledc", "esp_driver_gptimer"),
            id="i2c_ledc_ac_dimmer",
        ),
        # esp-tls comes back through request_tls(); a per-owner config makes
        # a dropped request from any single one fail the test.
        pytest.param(
            "exclusion_reincludes_http_request.yaml",
            ("esp-tls", "esp_http_client"),
            id="http_request",
        ),
        pytest.param(
            # "mqtt" itself is deliberately not asserted: on IDF >= 6.0 it
            # is a managed component and never leaves the exclusion set.
            "exclusion_reincludes_mqtt.yaml",
            ("esp-tls",),
            id="mqtt",
        ),
        pytest.param(
            # Basic auth uses mbedtls_base64_encode directly, so no esp-tls.
            "exclusion_reincludes_web_server.yaml",
            ("esp_http_server",),
            id="web_server_idf",
        ),
        pytest.param(
            "nvs_encryption_s3.yaml",
            ("nvs_sec_provider",),
            id="nvs_encryption",
        ),
        pytest.param(
            "exclusion_reincludes_nvs_sdkconfig.yaml",
            ("nvs_sec_provider",),
            id="nvs_encryption_raw_sdkconfig",
        ),
        pytest.param(
            "exclusion_reincludes_camera_web_server.yaml",
            ("esp_http_server",),
            id="esp32_camera_web_server",
        ),
        pytest.param(
            "exclusion_reincludes_nextion.yaml",
            ("esp-tls", "esp_http_client"),
            id="nextion",
        ),
        pytest.param(
            # esp_wifi/wpa_supplicant from request_wifi(), bt from
            # request_bluetooth(), esp_coex from esp32_ble_tracker's software
            # coexistence (defaults on with wifi). esp_phy stays excluded;
            # IDF requirement expansion pulls it back via esp_wifi.
            "exclusion_reincludes_wifi_ble.yaml",
            ("esp_wifi", "wpa_supplicant", "bt", "esp_coex"),
            id="wifi_ble",
        ),
        pytest.param(
            "exclusion_reincludes_espnow.yaml",
            ("esp_wifi",),
            id="espnow",
        ),
        pytest.param(
            # temprature_sens_read() on the original ESP32 lives in the esp_phy blob.
            "exclusion_reincludes_internal_temperature.yaml",
            ("esp_phy",),
            id="internal_temperature",
        ),
    ],
)
def test_default_exclusions_reincluded_by_owning_components(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    reincluded: tuple[str, ...],
) -> None:
    """Components whose IDF driver is excluded by default must re-include it
    during codegen; a dropped include_builtin_idf_component() call would only
    surface as a missing-header failure in a full compile job."""
    generate_main(component_config_path(config_file))
    excluded = CORE.data[KEY_ESP32][KEY_EXCLUDE_COMPONENTS]

    for name in reincluded:
        assert name not in excluded, f"{name} should have been re-included"

    # Components no part of this config touches stay excluded.
    assert "unity" in excluded
    assert "fatfs" in excluded
    # The HTTP server only comes back for configs that run one.
    assert ("esp_http_server" in excluded) == ("esp_http_server" not in reincluded)


def test_esp_phy_stays_excluded_for_internal_temperature_on_newer_variants(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Only the original ESP32 reads the PHY blob; other variants use esp_driver_tsens."""
    generate_main(component_config_path("exclusion_stays_internal_temperature_s3.yaml"))
    assert "esp_phy" in CORE.data[KEY_ESP32][KEY_EXCLUDE_COMPONENTS]


def test_nvs_sec_provider_stays_excluded_when_encryption_is_off(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """An explicit CONFIG_NVS_ENCRYPTION=n keeps nvs_sec_provider excluded."""
    generate_main(component_config_path("exclusion_stays_nvs_sdkconfig_off.yaml"))
    assert "nvs_sec_provider" in CORE.data[KEY_ESP32][KEY_EXCLUDE_COMPONENTS]


def test_require_fatfs_reincludes_only_fatfs() -> None:
    """require_fatfs() sets the flag and takes only fatfs off the default exclusions."""
    CORE.data[KEY_ESP32] = {
        KEY_EXCLUDE_COMPONENTS: set(DEFAULT_EXCLUDED_IDF_COMPONENTS)
    }

    require_fatfs()

    assert CORE.data[KEY_ESP32][KEY_FATFS_REQUIRED] is True
    assert CORE.data[KEY_ESP32][KEY_EXCLUDE_COMPONENTS] == set(
        DEFAULT_EXCLUDED_IDF_COMPONENTS
    ) - {"fatfs"}


_BUNDLE_OPTIONS = (
    "CONFIG_MBEDTLS_CERTIFICATE_BUNDLE",
    "CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_CMN",
    "CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL",
)


@pytest.mark.parametrize(
    ("config_file", "expected"),
    [
        pytest.param("exclusion_reincludes.yaml", (False, None, None), id="no_tls"),
        pytest.param(
            "certificate_bundle_http_request.yaml",
            (True, True, False),
            id="http_request",
        ),
        pytest.param(
            "exclusion_reincludes_http_request.yaml",
            (False, None, None),
            id="http_request_no_verify",
        ),
        pytest.param(
            "certificate_bundle_full.yaml", (True, None, True), id="full_option"
        ),
        pytest.param(
            "certificate_bundle_arduino_tls.yaml",
            (True, True, False),
            id="arduino_network_client_secure",
        ),
    ],
)
def test_certificate_bundle_sdkconfig(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    expected: tuple[bool | None, ...],
) -> None:
    """The bundle and its CMN/FULL variant are written only when requested."""
    generate_main(component_config_path(config_file))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert tuple(sdkconfig.get(name) for name in _BUNDLE_OPTIONS) == expected


@pytest.mark.parametrize(
    ("config_file", "tls13", "peer_cert"),
    [
        pytest.param("tls13_option.yaml", True, True, id="option"),
        pytest.param("tls13_option_user_off.yaml", False, False, id="user_off_wins"),
    ],
)
def test_enable_mbedtls_tls13_option(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    tls13: bool,
    peer_cert: bool,
) -> None:
    """enable_mbedtls_tls13 with a TLS user turns TLS 1.3 and the peer certificate on; a user n wins."""
    generate_main(component_config_path(config_file))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]

    def enabled(name: str) -> bool:
        value = sdkconfig.get(name)
        return (
            value.value == "y"
            if isinstance(value, RawSdkconfigValue)
            else value is True
        )

    assert enabled("CONFIG_MBEDTLS_SSL_PROTO_TLS1_3") is tls13
    assert enabled("CONFIG_MBEDTLS_SSL_KEEP_PEER_CERTIFICATE") is peer_cert


def test_user_sdkconfig_certificate_bundle_wins(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """A raw sdkconfig_options bundle setting is kept and still pins CMN."""
    generate_main(component_config_path("certificate_bundle_sdkconfig.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    value = sdkconfig["CONFIG_MBEDTLS_CERTIFICATE_BUNDLE"]
    assert isinstance(value, RawSdkconfigValue)
    assert value.value == "y"
    assert sdkconfig.get("CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_CMN") is True
    assert sdkconfig.get("CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL") is False


_TLS_OFF_CRYPTO = {
    "CONFIG_MBEDTLS_ECP_C": False,
    "CONFIG_MBEDTLS_PEM_WRITE_C": False,
    "CONFIG_MBEDTLS_X509_CRL_PARSE_C": False,
    "CONFIG_MBEDTLS_X509_CSR_PARSE_C": False,
}
_TLS_OFF_IDF5 = {
    "CONFIG_MBEDTLS_TLS_DISABLED": True,
    "CONFIG_ESP_WIFI_ENTERPRISE_SUPPORT": False,
    **_TLS_OFF_CRYPTO,
}
_TLS_OFF_IDF6 = {
    "CONFIG_MBEDTLS_TLS_ENABLED": False,
    "CONFIG_ESP_WIFI_ENTERPRISE_SUPPORT": False,
    **_TLS_OFF_CRYPTO,
    "CONFIG_MBEDTLS_PEM_PARSE_C": False,
    "CONFIG_MBEDTLS_LARGE_KEY_SOFTWARE_MPI": False,
    **dict.fromkeys(MBEDTLS_NON_P256_CURVE_OPTIONS, False),
}
_TLS_OFF_IDF6_KEEP_ECP = {
    k: v for k, v in _TLS_OFF_IDF6.items() if k != "CONFIG_MBEDTLS_ECP_C"
}
_CIPHER_MODES_OFF = dict.fromkeys(MBEDTLS_UNUSED_CIPHER_MODE_OPTIONS, False)
_SHA512_OFF = {
    "CONFIG_MBEDTLS_SHA384_C": False,
    "CONFIG_MBEDTLS_SHA512_C": False,
}
_PEER_CERT_PKCS7_OFF = {
    "CONFIG_MBEDTLS_SSL_KEEP_PEER_CERTIFICATE": False,
    "CONFIG_MBEDTLS_PKCS7_C": False,
}
_TLS_EXTRAS_OFF = dict.fromkeys(MBEDTLS_TLS_EXTRA_OPTIONS, False)
# What every ESP-IDF 6 build without a TLS or SHA-512 requester also trims.
_IDF6_TRIMS = {
    **_TLS_EXTRAS_OFF,
    **_PEER_CERT_PKCS7_OFF,
    **_SHA512_OFF,
    **_CIPHER_MODES_OFF,
}
_TLS_CLIENT_ONLY = {
    "CONFIG_MBEDTLS_TLS_CLIENT_ONLY": True,
    "CONFIG_MBEDTLS_TLS_SERVER_AND_CLIENT": False,
}
_IDF5 = cv.Version(5, 5, 5)
_IDF6 = cv.Version(6, 0, 0)
_IDF61 = cv.Version(6, 1, 1)


@pytest.mark.parametrize(
    ("framework", "idf", "data", "preset", "expected", "excluded"),
    [
        pytest.param(
            PlatformFramework.ESP32_IDF,
            _IDF5,
            MbedtlsSdkconfigData(),
            {},
            {**_TLS_OFF_IDF5, **_TLS_EXTRAS_OFF, **_PEER_CERT_PKCS7_OFF},
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf5_no_tls_user",
        ),
        pytest.param(
            # An external component that only re-included esp-tls keeps TLS.
            PlatformFramework.ESP32_IDF,
            _IDF5,
            MbedtlsSdkconfigData(),
            {},
            {**_TLS_CLIENT_ONLY, **_TLS_EXTRAS_OFF, **_PEER_CERT_PKCS7_OFF},
            set(_ESP_TLS_LINKING_COMPONENTS) - {"esp-tls"},
            id="idf_esp_tls_reincluded",
        ),
        pytest.param(
            # esp_http_client links esp_tls itself, so re-including it counts too.
            PlatformFramework.ESP32_IDF,
            _IDF5,
            MbedtlsSdkconfigData(),
            {},
            {**_TLS_CLIENT_ONLY, **_TLS_EXTRAS_OFF, **_PEER_CERT_PKCS7_OFF},
            set(_ESP_TLS_LINKING_COMPONENTS) - {"esp_http_client"},
            id="idf_http_client_reincluded",
        ),
        pytest.param(
            PlatformFramework.ESP32_IDF,
            _IDF6,
            MbedtlsSdkconfigData(),
            {},
            {
                **_TLS_OFF_IDF6,
                **_IDF6_TRIMS,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf6_drops_sha512",
        ),
        pytest.param(
            # 6.1's esp_wifi_remote enterprise option would select TLS back on.
            PlatformFramework.ESP32_IDF,
            _IDF61,
            MbedtlsSdkconfigData(),
            {},
            {
                **_TLS_OFF_IDF6,
                "CONFIG_WIFI_RMT_ENTERPRISE_SUPPORT": False,
                **_IDF6_TRIMS,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf61_remote_enterprise_off",
        ),
        pytest.param(
            # With TLS kept, the curves servers use (P-256, P-384, P-521,
            # X25519), PEM, large-key MPI and SHA-384 (for certificate chains)
            # stay; Brainpool, secp256k1 and the unused cipher modes go.
            PlatformFramework.ESP32_IDF,
            _IDF6,
            MbedtlsSdkconfigData(tls_required=True),
            {},
            {
                **_TLS_CLIENT_ONLY,
                **_TLS_EXTRAS_OFF,
                **_PEER_CERT_PKCS7_OFF,
                **dict.fromkeys(MBEDTLS_RARE_TLS_CURVE_OPTIONS, False),
                **_CIPHER_MODES_OFF,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf6_tls_keeps_common_curves",
        ),
        pytest.param(
            # A user sdkconfig_options value wins over a curve trim.
            PlatformFramework.ESP32_IDF,
            _IDF6,
            MbedtlsSdkconfigData(),
            {"CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED": RawSdkconfigValue("y")},
            {
                **_TLS_OFF_IDF6,
                "CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED": RawSdkconfigValue("y"),
                **_IDF6_TRIMS,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf6_user_curve_wins",
        ),
        pytest.param(
            # A user choice for a rare curve still wins with TLS on.
            PlatformFramework.ESP32_IDF,
            _IDF6,
            MbedtlsSdkconfigData(tls_required=True),
            {"CONFIG_MBEDTLS_ECP_DP_BP256R1_ENABLED": RawSdkconfigValue("y")},
            {
                "CONFIG_MBEDTLS_ECP_DP_BP256R1_ENABLED": RawSdkconfigValue("y"),
                **_TLS_CLIENT_ONLY,
                **_TLS_EXTRAS_OFF,
                **_PEER_CERT_PKCS7_OFF,
                **dict.fromkeys(
                    (
                        option
                        for option in MBEDTLS_RARE_TLS_CURVE_OPTIONS
                        if option != "CONFIG_MBEDTLS_ECP_DP_BP256R1_ENABLED"
                    ),
                    False,
                ),
                **_CIPHER_MODES_OFF,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf6_tls_user_rare_curve_wins",
        ),
        pytest.param(
            # Wi-Fi Enterprise keeps the rare curves for private RADIUS PKIs.
            PlatformFramework.ESP32_IDF,
            _IDF6,
            MbedtlsSdkconfigData(tls_required=True),
            {"CONFIG_ESP_WIFI_ENTERPRISE_SUPPORT": True},
            {
                "CONFIG_ESP_WIFI_ENTERPRISE_SUPPORT": True,
                **_TLS_CLIENT_ONLY,
                **_TLS_EXTRAS_OFF,
                **_PEER_CERT_PKCS7_OFF,
                **_CIPHER_MODES_OFF,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf6_eap_keeps_rare_curves",
        ),
        pytest.param(
            # So does esp_wifi_remote's Enterprise option on IDF 6.1.
            PlatformFramework.ESP32_IDF,
            _IDF61,
            MbedtlsSdkconfigData(tls_required=True),
            {"CONFIG_WIFI_RMT_ENTERPRISE_SUPPORT": RawSdkconfigValue("y")},
            {
                "CONFIG_WIFI_RMT_ENTERPRISE_SUPPORT": RawSdkconfigValue("y"),
                **_TLS_CLIENT_ONLY,
                **_TLS_EXTRAS_OFF,
                **_PEER_CERT_PKCS7_OFF,
                **_CIPHER_MODES_OFF,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf6_remote_eap_keeps_rare_curves",
        ),
        pytest.param(
            # A P-384 app signing key keeps the P-384 curve.
            PlatformFramework.ESP32_IDF,
            _IDF6,
            MbedtlsSdkconfigData(),
            {"CONFIG_SECURE_BOOT_ECDSA_KEY_LEN_384_BITS": RawSdkconfigValue("y")},
            {
                **{
                    k: v
                    for k, v in _TLS_OFF_IDF6.items()
                    if k != "CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED"
                },
                "CONFIG_SECURE_BOOT_ECDSA_KEY_LEN_384_BITS": RawSdkconfigValue("y"),
                **_IDF6_TRIMS,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf6_p384_signing_key_keeps_curve",
        ),
        pytest.param(
            PlatformFramework.ESP32_IDF,
            _IDF6,
            MbedtlsSdkconfigData(sha512_required=True),
            {},
            {
                **_TLS_OFF_IDF6,
                **_TLS_EXTRAS_OFF,
                **_PEER_CERT_PKCS7_OFF,
                **_CIPHER_MODES_OFF,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf6_sha512_required",
        ),
        pytest.param(
            # require_mbedtls_curve25519() keeps ECP and Curve25519 out of the trim.
            PlatformFramework.ESP32_IDF,
            _IDF6,
            MbedtlsSdkconfigData(ecp_required=True, curve25519_required=True),
            {},
            {
                **_TLS_OFF_IDF6_KEEP_ECP,
                "CONFIG_MBEDTLS_ECP_DP_CURVE25519_ENABLED": True,
                **_IDF6_TRIMS,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf6_curve25519_required",
        ),
        pytest.param(
            # A user choice for Curve25519 still wins.
            PlatformFramework.ESP32_IDF,
            _IDF6,
            MbedtlsSdkconfigData(ecp_required=True, curve25519_required=True),
            {"CONFIG_MBEDTLS_ECP_DP_CURVE25519_ENABLED": RawSdkconfigValue("n")},
            {
                **_TLS_OFF_IDF6_KEEP_ECP,
                "CONFIG_MBEDTLS_ECP_DP_CURVE25519_ENABLED": RawSdkconfigValue("n"),
                **_IDF6_TRIMS,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf6_curve25519_user_wins",
        ),
        pytest.param(
            PlatformFramework.ESP32_IDF,
            _IDF5,
            MbedtlsSdkconfigData(ecp_required=True),
            {},
            {
                **{
                    k: v
                    for k, v in _TLS_OFF_IDF5.items()
                    if k != "CONFIG_MBEDTLS_ECP_C"
                },
                **_TLS_EXTRAS_OFF,
                **_PEER_CERT_PKCS7_OFF,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf_ecp_without_tls",
        ),
        pytest.param(
            PlatformFramework.ESP32_IDF,
            _IDF5,
            MbedtlsSdkconfigData(),
            {"CONFIG_MBEDTLS_ECP_C": RawSdkconfigValue("y")},
            {
                **_TLS_OFF_IDF5,
                "CONFIG_MBEDTLS_ECP_C": RawSdkconfigValue("y"),
                **_TLS_EXTRAS_OFF,
                **_PEER_CERT_PKCS7_OFF,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf_user_ecp_wins",
        ),
        pytest.param(
            PlatformFramework.ESP32_IDF,
            _IDF5,
            MbedtlsSdkconfigData(peer_cert_required=True, pkcs7_required=True),
            {},
            {
                **_TLS_OFF_IDF5,
                **_TLS_EXTRAS_OFF,
                "CONFIG_MBEDTLS_SSL_KEEP_PEER_CERTIFICATE": True,
                "CONFIG_MBEDTLS_PKCS7_C": True,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf_peer_cert_pkcs7_required",
        ),
        pytest.param(
            PlatformFramework.ESP32_IDF,
            _IDF5,
            MbedtlsSdkconfigData(disable_peer_cert=False, disable_pkcs7=False),
            {},
            {**_TLS_OFF_IDF5, **_TLS_EXTRAS_OFF},
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf_advanced_disables_off",
        ),
        pytest.param(
            # TLS 1.3 depends on the peer certificate in Kconfig.
            PlatformFramework.ESP32_IDF,
            _IDF5,
            MbedtlsSdkconfigData(tls_required=True),
            {"CONFIG_MBEDTLS_SSL_PROTO_TLS1_3": RawSdkconfigValue("y")},
            {
                "CONFIG_MBEDTLS_SSL_PROTO_TLS1_3": RawSdkconfigValue("y"),
                **_TLS_CLIENT_ONLY,
                **_TLS_EXTRAS_OFF,
                "CONFIG_MBEDTLS_SSL_KEEP_PEER_CERTIFICATE": True,
                "CONFIG_MBEDTLS_PKCS7_C": False,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf_tls13_keeps_peer_cert",
        ),
        pytest.param(
            # A user choice for the peer certificate still wins over TLS 1.3.
            PlatformFramework.ESP32_IDF,
            _IDF5,
            MbedtlsSdkconfigData(tls_required=True),
            {
                "CONFIG_MBEDTLS_SSL_PROTO_TLS1_3": RawSdkconfigValue("y"),
                "CONFIG_MBEDTLS_SSL_KEEP_PEER_CERTIFICATE": RawSdkconfigValue("n"),
            },
            {
                "CONFIG_MBEDTLS_SSL_PROTO_TLS1_3": RawSdkconfigValue("y"),
                "CONFIG_MBEDTLS_SSL_KEEP_PEER_CERTIFICATE": RawSdkconfigValue("n"),
                **_TLS_CLIENT_ONLY,
                **_TLS_EXTRAS_OFF,
                "CONFIG_MBEDTLS_PKCS7_C": False,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf_tls13_user_peer_cert_wins",
        ),
        pytest.param(
            # require_mbedtls_tls13() turns TLS 1.3 on, and with it the peer certificate.
            PlatformFramework.ESP32_IDF,
            _IDF5,
            MbedtlsSdkconfigData(tls_required=True, tls13_required=True),
            {},
            {
                **_TLS_CLIENT_ONLY,
                **_TLS_EXTRAS_OFF,
                "CONFIG_MBEDTLS_SSL_PROTO_TLS1_3": True,
                "CONFIG_MBEDTLS_SSL_KEEP_PEER_CERTIFICATE": True,
                "CONFIG_MBEDTLS_PKCS7_C": False,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf_tls13_required",
        ),
        pytest.param(
            # A user choice to leave TLS 1.3 off wins over require_mbedtls_tls13().
            PlatformFramework.ESP32_IDF,
            _IDF5,
            MbedtlsSdkconfigData(tls_required=True, tls13_required=True),
            {"CONFIG_MBEDTLS_SSL_PROTO_TLS1_3": RawSdkconfigValue("n")},
            {
                "CONFIG_MBEDTLS_SSL_PROTO_TLS1_3": RawSdkconfigValue("n"),
                **_TLS_CLIENT_ONLY,
                **_TLS_EXTRAS_OFF,
                **_PEER_CERT_PKCS7_OFF,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf_tls13_user_off_wins",
        ),
        pytest.param(
            # Without a TLS user, TLS is compiled out and TLS 1.3 is left alone.
            PlatformFramework.ESP32_IDF,
            _IDF5,
            MbedtlsSdkconfigData(tls13_required=True),
            {},
            {**_TLS_OFF_IDF5, **_TLS_EXTRAS_OFF, **_PEER_CERT_PKCS7_OFF},
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf_tls13_required_without_tls",
        ),
        pytest.param(
            # advanced: disable_mbedtls_tls: false keeps TLS with no requester.
            PlatformFramework.ESP32_IDF,
            _IDF5,
            MbedtlsSdkconfigData(disable_tls=False),
            {},
            {**_TLS_CLIENT_ONLY, **_TLS_EXTRAS_OFF, **_PEER_CERT_PKCS7_OFF},
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf_disable_tls_opt_out",
        ),
        pytest.param(
            # require_mbedtls_tls() keeps TLS with every wrapper still excluded.
            PlatformFramework.ESP32_IDF,
            _IDF5,
            MbedtlsSdkconfigData(tls_required=True),
            {},
            {**_TLS_CLIENT_ONLY, **_TLS_EXTRAS_OFF, **_PEER_CERT_PKCS7_OFF},
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="idf_require_mbedtls_tls",
        ),
        pytest.param(
            # TLS kept: a required server role blocks the client-only trim.
            PlatformFramework.ESP32_IDF,
            _IDF5,
            MbedtlsSdkconfigData(tls_server_required=True),
            {},
            {**_TLS_EXTRAS_OFF, **_PEER_CERT_PKCS7_OFF},
            set(_ESP_TLS_LINKING_COMPONENTS) - {"esp-tls"},
            id="idf_tls_server_required",
        ),
        pytest.param(
            PlatformFramework.ESP32_ARDUINO,
            _IDF5,
            MbedtlsSdkconfigData(),
            {},
            {**_TLS_CLIENT_ONLY, **_TLS_EXTRAS_OFF, **_PEER_CERT_PKCS7_OFF},
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="arduino_keeps_tls",
        ),
        pytest.param(
            # Arduino on ESP-IDF 6 keeps TLS, so every cipher mode and SHA-384.
            PlatformFramework.ESP32_ARDUINO,
            _IDF6,
            MbedtlsSdkconfigData(),
            {},
            {
                **_TLS_CLIENT_ONLY,
                **_TLS_EXTRAS_OFF,
                **_PEER_CERT_PKCS7_OFF,
            },
            set(_ESP_TLS_LINKING_COMPONENTS),
            id="arduino_idf6_keeps_cipher_modes",
        ),
    ],
)
def test_reconcile_mbedtls_sdkconfig(
    set_core_config: SetCoreConfigCallable,
    framework: PlatformFramework,
    idf: cv.Version,
    data: MbedtlsSdkconfigData,
    preset: dict[str, Any],
    expected: dict[str, Any],
    excluded: set[str],
) -> None:
    """The FINAL-priority reconciler turns TLS off only when nothing requested it;
    user sdkconfig_options always win."""
    set_core_config(framework)
    CORE.data[KEY_ESP32] = {
        KEY_VARIANT: VARIANT_ESP32,
        KEY_IDF_VERSION: idf,
        KEY_SDKCONFIG_OPTIONS: dict(preset),
        KEY_MBEDTLS_SDKCONFIG: data,
        KEY_EXCLUDE_COMPONENTS: excluded,
    }

    asyncio.run(_reconcile_mbedtls_sdkconfig())

    assert CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS] == expected


_WIFI = NetworkSdkconfigData(wifi=True)


def test_require_mbedtls_curve25519_keeps_ecp(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Curve25519 needs ECP, so the helper asks for both."""
    set_core_config(PlatformFramework.ESP32_IDF)
    _seed_mbedtls()
    require_mbedtls_curve25519()
    assert CORE.data[KEY_ESP32][KEY_MBEDTLS_SDKCONFIG] == MbedtlsSdkconfigData(
        ecp_required=True, curve25519_required=True
    )


def _seed_mbedtls(
    *,
    variant: str = VARIANT_ESP32,
    idf: cv.Version = _IDF61,
    preset: dict[str, Any] | None = None,
    data: MbedtlsSdkconfigData | None = None,
    net: NetworkSdkconfigData | None = None,
) -> None:
    """Seed the esp32 data _reconcile_mbedtls_sdkconfig() reads."""
    CORE.data[KEY_ESP32] = {
        KEY_VARIANT: variant,
        KEY_IDF_VERSION: idf,
        KEY_SDKCONFIG_OPTIONS: dict(preset or {}),
        KEY_MBEDTLS_SDKCONFIG: data or MbedtlsSdkconfigData(),
        KEY_NETWORK_SDKCONFIG: net or NetworkSdkconfigData(),
        KEY_EXCLUDE_COMPONENTS: set(_ESP_TLS_LINKING_COMPONENTS),
    }


@pytest.mark.parametrize(
    ("variant", "net", "data", "preset", "rsa_off"),
    [
        pytest.param(
            VARIANT_ESP32,
            _WIFI,
            MbedtlsSdkconfigData(),
            {},
            True,
            id="no_tls_drops_rsa",
        ),
        pytest.param(
            VARIANT_ESP32,
            _WIFI,
            MbedtlsSdkconfigData(),
            {
                "CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT": True,
                "CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME": True,
            },
            False,
            id="rsa_signed_ota_keeps_rsa",
        ),
        pytest.param(
            VARIANT_ESP32,
            _WIFI,
            MbedtlsSdkconfigData(),
            {
                "CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT": True,
                "CONFIG_SECURE_SIGNED_APPS_ECDSA_V2_SCHEME": True,
            },
            True,
            id="ecdsa_signed_ota_drops_rsa",
        ),
        pytest.param(
            VARIANT_ESP32,
            _WIFI,
            MbedtlsSdkconfigData(tls_required=True),
            {},
            False,
            id="tls_keeps_rsa",
        ),
        pytest.param(
            VARIANT_ESP32,
            _WIFI,
            MbedtlsSdkconfigData(),
            {"CONFIG_SECURE_BOOT": RawSdkconfigValue("y")},
            False,
            id="secure_boot_keeps_rsa",
        ),
        pytest.param(
            VARIANT_ESP32,
            _WIFI,
            MbedtlsSdkconfigData(),
            {"CONFIG_MBEDTLS_RSA_C": RawSdkconfigValue("y")},
            False,
            id="user_rsa_keeps_group",
        ),
        pytest.param(
            VARIANT_ESP32,
            _WIFI,
            MbedtlsSdkconfigData(),
            {"CONFIG_MBEDTLS_PKCS1_V15": RawSdkconfigValue("y")},
            False,
            id="user_padding_keeps_group",
        ),
        pytest.param(
            VARIANT_ESP32,
            NetworkSdkconfigData(),
            MbedtlsSdkconfigData(),
            {},
            False,
            id="no_wifi_keeps_rsa",
        ),
        pytest.param(
            VARIANT_ESP32,
            _WIFI,
            MbedtlsSdkconfigData(),
            {"CONFIG_ESP_WIFI_MBEDTLS_CRYPTO": RawSdkconfigValue("n")},
            False,
            id="wifi_internal_crypto_keeps_rsa",
        ),
        pytest.param(
            VARIANT_ESP32P4, _WIFI, MbedtlsSdkconfigData(), {}, False, id="hosted_wifi"
        ),
        pytest.param(
            VARIANT_ESP32,
            NetworkSdkconfigData(),
            MbedtlsSdkconfigData(ecp_required=True),
            {},
            True,
            id="ecp_required_drops_rsa",
        ),
        pytest.param(
            VARIANT_ESP32,
            NetworkSdkconfigData(),
            MbedtlsSdkconfigData(),
            {"CONFIG_MBEDTLS_ECP_C": RawSdkconfigValue("y")},
            True,
            id="user_ecp_drops_rsa",
        ),
    ],
)
def test_reconcile_mbedtls_psa_user_config(
    set_core_config: SetCoreConfigCallable,
    idf_tools_in_tmp: Path,
    variant: str,
    net: NetworkSdkconfigData,
    data: MbedtlsSdkconfigData,
    preset: dict[str, Any],
    rsa_off: bool,
) -> None:
    """On ESP-IDF 6 with the native toolchain the PSA user config header is
    installed next to ESP-IDF and passed to every component. RSA goes only when
    nothing needs it and ECP keeps the PK layer that X.509 parsing needs."""
    set_core_config(PlatformFramework.ESP32_IDF)
    CORE.toolchain = Toolchain.ESP_IDF
    _seed_mbedtls(variant=variant, preset=preset, data=data, net=net)

    asyncio.run(_reconcile_mbedtls_sdkconfig())

    (header,) = (idf_tools_in_tmp / "esphome").glob("psa_user_config.*.h")
    assert header.read_text() == PSA_USER_CONFIG_SOURCE.read_text()
    assert path_define_flag("MBEDTLS_USER_CONFIG_FILE", header) in CORE.build_flags
    opts = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    for option in MBEDTLS_RSA_OPTIONS:
        if option not in preset:
            assert (opts.get(option) is False) is rsa_off


def test_reconcile_mbedtls_psa_user_config_flag_is_per_machine(
    set_core_config: SetCoreConfigCallable, tmp_path: Path
) -> None:
    """The header flag reaches every ESP-IDF compile line, so it must not depend
    on the build directory, or each device misses the shared ccache."""
    flags = []
    for device in ("a", "b"):
        set_core_config(PlatformFramework.ESP32_IDF)
        CORE.toolchain = Toolchain.ESP_IDF
        CORE.build_path = tmp_path / device
        _seed_mbedtls(net=_WIFI)
        asyncio.run(_reconcile_mbedtls_sdkconfig())
        flags.append(
            {f for f in CORE.build_flags if f.startswith("-DMBEDTLS_USER_CONFIG_FILE")}
        )
    assert len(flags[0]) == 1
    assert flags[0] == flags[1]


@pytest.mark.parametrize(
    ("requests", "flag"),
    [
        pytest.param((), None, id="none"),
        pytest.param((7,), "-DESPHOME_PSA_PERSISTENT_KEY_SLOTS=7", id="one"),
        pytest.param((7, 2), "-DESPHOME_PSA_PERSISTENT_KEY_SLOTS=9", id="added_up"),
    ],
)
def test_reconcile_psa_persistent_key_slots(
    set_core_config: SetCoreConfigCallable,
    idf_tools_in_tmp: Path,
    requests: tuple[int, ...],
    flag: str | None,
) -> None:
    """Requests add up and reach the PSA user config header as one define; without
    any the header drops PSA storage and keeps one cache slot."""
    set_core_config(PlatformFramework.ESP32_IDF)
    CORE.toolchain = Toolchain.ESP_IDF
    _seed_mbedtls(net=_WIFI)
    for count in requests:
        request_psa_persistent_key_slots(count)

    asyncio.run(_reconcile_mbedtls_sdkconfig())

    flags = {f for f in CORE.build_flags if "ESPHOME_PSA_PERSISTENT_KEY_SLOTS" in f}
    assert flags == ({flag} if flag else set())


@pytest.mark.parametrize("count", [0, -1])
def test_request_psa_persistent_key_slots_rejects_no_slots(count: int) -> None:
    _seed_mbedtls()
    with pytest.raises(ValueError, match="at least 1"):
        request_psa_persistent_key_slots(count)


def test_request_psa_persistent_key_slots_after_reconcile_raises(
    set_core_config: SetCoreConfigCallable, idf_tools_in_tmp: Path
) -> None:
    """A late request would leave PSA storage compiled out, so it fails the build."""
    set_core_config(PlatformFramework.ESP32_IDF)
    CORE.toolchain = Toolchain.ESP_IDF
    _seed_mbedtls(net=_WIFI)
    asyncio.run(_reconcile_mbedtls_sdkconfig())

    with pytest.raises(ValueError, match="call it from to_code"):
        request_psa_persistent_key_slots(7)


@pytest.mark.parametrize(
    ("framework", "toolchain", "idf"),
    [
        pytest.param(
            PlatformFramework.ESP32_IDF, Toolchain.PLATFORMIO, _IDF61, id="platformio"
        ),
        pytest.param(PlatformFramework.ESP32_IDF, Toolchain.ESP_IDF, _IDF5, id="idf5"),
        pytest.param(
            PlatformFramework.ESP32_ARDUINO, Toolchain.ESP_IDF, _IDF61, id="arduino"
        ),
    ],
)
def test_reconcile_mbedtls_psa_user_config_not_applied(
    set_core_config: SetCoreConfigCallable,
    tmp_path: Path,
    framework: PlatformFramework,
    toolchain: Toolchain,
    idf: cv.Version,
) -> None:
    """The header only reaches every component on the native ESP-IDF toolchain,
    only ESP-IDF 6 needs it, and Arduino calls mbedTLS directly, so otherwise
    neither it nor the RSA trim is applied."""
    set_core_config(framework)
    CORE.toolchain = toolchain
    _seed_mbedtls(idf=idf, net=_WIFI)

    asyncio.run(_reconcile_mbedtls_sdkconfig())

    assert not any("MBEDTLS_USER_CONFIG_FILE" in flag for flag in CORE.build_flags)
    opts = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert not any(option in opts for option in MBEDTLS_RSA_OPTIONS)


@pytest.mark.parametrize(
    ("wifi_included", "net", "preset", "keeps_sha1"),
    [
        pytest.param(False, NetworkSdkconfigData(), {}, False, id="ethernet_only"),
        pytest.param(True, NetworkSdkconfigData(), {}, True, id="esp_wifi_included"),
        pytest.param(
            False,
            NetworkSdkconfigData(bluetooth=True),
            {},
            True,
            id="bluetooth_links_esp_wifi",
        ),
        pytest.param(
            False,
            NetworkSdkconfigData(),
            {"CONFIG_HTTPD_WS_SUPPORT": RawSdkconfigValue("y")},
            True,
            id="websocket_server",
        ),
        pytest.param(
            False,
            NetworkSdkconfigData(),
            {"CONFIG_LWIP_PPP_SUPPORT": True},
            True,
            id="ppp",
        ),
    ],
)
def test_reconcile_mbedtls_sha1_without_tls(
    set_core_config: SetCoreConfigCallable,
    wifi_included: bool,
    net: NetworkSdkconfigData,
    preset: dict[str, Any],
    keeps_sha1: bool,
) -> None:
    """Without TLS, SHA-1 stays whenever esp_wifi is linked (re-included by
    wifi:, espnow, esp32_hosted or an external component, or pulled in by
    Bluetooth), for a websocket server or for PPP."""
    set_core_config(PlatformFramework.ESP32_IDF)
    _seed_mbedtls(idf=_IDF6, preset=preset, net=net)
    if not wifi_included:
        CORE.data[KEY_ESP32][KEY_EXCLUDE_COMPONENTS].add("esp_wifi")

    asyncio.run(_reconcile_mbedtls_sdkconfig())

    opts = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert opts.get("CONFIG_MBEDTLS_SHA1_C") is (None if keeps_sha1 else False)


@pytest.mark.parametrize(
    ("variant", "idf", "preset", "keeps_xts"),
    [
        pytest.param(VARIANT_ESP32, _IDF6, {}, False, id="hardware_aes"),
        pytest.param(VARIANT_ESP32C2, _IDF6, {}, True, id="c2_no_aes"),
        pytest.param(VARIANT_ESP32H4, _IDF6, {}, True, id="h4_idf60_no_aes"),
        pytest.param(VARIANT_ESP32H4, _IDF61, {}, False, id="h4_idf61_aes"),
        pytest.param(
            VARIANT_ESP32,
            _IDF6,
            {"CONFIG_MBEDTLS_HARDWARE_AES": RawSdkconfigValue("n")},
            True,
            id="user_software_aes",
        ),
        pytest.param(
            VARIANT_ESP32,
            _IDF6,
            {"CONFIG_SPIRAM_CACHE_WORKAROUND_STRATEGY_DUPLDST": True},
            True,
            id="psram_dupldst",
        ),
    ],
)
def test_reconcile_mbedtls_software_aes_keeps_xts(
    set_core_config: SetCoreConfigCallable,
    variant: str,
    idf: cv.Version,
    preset: dict[str, Any],
    keeps_xts: bool,
) -> None:
    """NVS always builds its encrypted partition code, which needs mbedTLS XTS
    when AES runs in software."""
    set_core_config(PlatformFramework.ESP32_IDF)
    _seed_mbedtls(variant=variant, idf=idf, preset=preset)

    asyncio.run(_reconcile_mbedtls_sdkconfig())

    opts = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert ("CONFIG_MBEDTLS_CIPHER_MODE_XTS" not in opts) is keeps_xts
    assert opts["CONFIG_MBEDTLS_CIPHER_MODE_CFB"] is False


@pytest.mark.parametrize(
    ("peer_cert", "warns"),
    [
        pytest.param(RawSdkconfigValue("n"), True, id="user_off_warns"),
        pytest.param(RawSdkconfigValue("y"), False, id="user_on"),
        pytest.param(None, False, id="unset"),
    ],
)
def test_reconcile_mbedtls_warns_when_peer_cert_drops_tls13(
    set_core_config: SetCoreConfigCallable,
    caplog: pytest.LogCaptureFixture,
    peer_cert: RawSdkconfigValue | None,
    warns: bool,
) -> None:
    """Turning off the peer certificate with TLS 1.3 on drops TLS 1.3, so say so."""
    set_core_config(PlatformFramework.ESP32_IDF)
    preset: dict[str, Any] = {"CONFIG_MBEDTLS_SSL_PROTO_TLS1_3": RawSdkconfigValue("y")}
    if peer_cert is not None:
        preset["CONFIG_MBEDTLS_SSL_KEEP_PEER_CERTIFICATE"] = peer_cert
    CORE.data[KEY_ESP32] = {
        KEY_VARIANT: VARIANT_ESP32,
        KEY_IDF_VERSION: _IDF5,
        KEY_SDKCONFIG_OPTIONS: preset,
        KEY_MBEDTLS_SDKCONFIG: MbedtlsSdkconfigData(tls_required=True),
        KEY_EXCLUDE_COMPONENTS: set(_ESP_TLS_LINKING_COMPONENTS),
    }

    with caplog.at_level(logging.WARNING):
        asyncio.run(_reconcile_mbedtls_sdkconfig())

    assert ("TLS 1.3 is disabled" in caplog.text) is warns


def test_esp_tls_linking_components_are_excluded_by_default() -> None:
    """The fallback scan is only a real signal while every name is excluded by default."""
    assert set(_ESP_TLS_LINKING_COMPONENTS) <= set(DEFAULT_EXCLUDED_IDF_COMPONENTS)


@pytest.mark.parametrize(
    ("options", "wants_tls"),
    [
        pytest.param({}, False, id="empty"),
        pytest.param({"CONFIG_MBEDTLS_TLS_SERVER_AND_CLIENT": "y"}, True, id="role_y"),
        pytest.param({"CONFIG_MBEDTLS_TLS_ENABLED": "n"}, False, id="enabled_n"),
        pytest.param({"CONFIG_MBEDTLS_TLS_DISABLED": "n"}, True, id="disabled_n"),
        pytest.param({"CONFIG_ESP_TLS_INSECURE": "y"}, True, id="esp_tls_prefix"),
        pytest.param(
            {"CONFIG_MBEDTLS_SSL_KEEP_PEER_CERTIFICATE": "n"},
            False,
            id="prefix_n_is_not_a_request",
        ),
        pytest.param({"CONFIG_ESP_HTTPS_OTA_ALLOW_HTTP": "y"}, True, id="https_prefix"),
        pytest.param({"CONFIG_OPENTHREAD_COMMISSIONER": "y"}, True, id="ot_dtls_y"),
        pytest.param({"CONFIG_OPENTHREAD_JOINER": "n"}, False, id="ot_dtls_n"),
        pytest.param({"CONFIG_OPENTHREAD_BORDER_ROUTER": "y"}, True, id="ot_br_y"),
        pytest.param(
            {"CONFIG_ESP_WIFI_ENTERPRISE_SUPPORT": "y"}, True, id="wifi_enterprise_y"
        ),
        pytest.param(
            {"CONFIG_WIFI_RMT_ENTERPRISE_SUPPORT": "y"},
            True,
            id="wifi_remote_enterprise_y",
        ),
        pytest.param({"CONFIG_LWIP_IPV6": "y"}, False, id="unrelated"),
    ],
)
def test_user_sdkconfig_wants_tls(options: dict[str, Any], wants_tls: bool) -> None:
    """The sdkconfig escape hatch reads values, never bare key presence."""
    assert _user_sdkconfig_wants_tls(options) is wants_tls


def _tls_compiled_out(sdkconfig: dict[str, Any]) -> bool:
    """IDF 6 compiles TLS out with CONFIG_MBEDTLS_TLS_ENABLED=n; IDF 5 has no
    prompt for that and uses CONFIG_MBEDTLS_TLS_DISABLED=y instead."""
    if idf_version() >= cv.Version(6, 0, 0):
        value = sdkconfig.get("CONFIG_MBEDTLS_TLS_ENABLED")
        if isinstance(value, RawSdkconfigValue):
            return value.value == "n"
        return value is False
    return sdkconfig.get("CONFIG_MBEDTLS_TLS_DISABLED") is True


@pytest.mark.parametrize(
    ("config_file", "tls_off", "ecp_off", "esp_tls_excluded"),
    [
        pytest.param("network_ethernet_only.yaml", True, True, True, id="ethernet_api"),
        pytest.param(
            "exclusion_reincludes_web_server.yaml",
            True,
            True,
            True,
            id="web_server_idf",
        ),
        pytest.param(
            "exclusion_reincludes_http_request.yaml",
            False,
            False,
            False,
            id="http_request",
        ),
        pytest.param("exclusion_reincludes_mqtt.yaml", False, False, False, id="mqtt"),
        pytest.param(
            "exclusion_reincludes_nextion.yaml", False, False, False, id="nextion"
        ),
        pytest.param("mbedtls_tls_wifi_eap.yaml", False, False, True, id="wifi_eap"),
        # zigbee needs no TLS, but keeps ECP for its Curve25519 key exchange
        pytest.param("tls_zigbee_c6.yaml", True, False, True, id="zigbee"),
        # A raw bundle keeps the TLS role but no longer compiles esp-tls.
        pytest.param(
            "certificate_bundle_sdkconfig.yaml", False, False, True, id="raw_bundle"
        ),
        pytest.param(
            "tls_sdkconfig_esp_tls.yaml", False, False, False, id="raw_esp_tls"
        ),
        # A role option set to n is not a request.
        pytest.param(
            "tls_sdkconfig_tls_enabled_n.yaml", True, True, True, id="raw_tls_enabled_n"
        ),
        # ECDSA signed OTA requests ECP itself (SECURE_SIGNED_APPS selects it too).
        pytest.param(
            "signed_ota_ecdsa256_c6.yaml", True, False, True, id="signed_ota_ecdsa"
        ),
    ],
)
def test_tls_disabled_sdkconfig(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    tls_off: bool,
    ecp_off: bool,
    esp_tls_excluded: bool,
) -> None:
    """TLS is compiled out unless a component or a raw sdkconfig option asks for it."""
    generate_main(component_config_path(config_file))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert _tls_compiled_out(sdkconfig) is tls_off
    assert sdkconfig.get("CONFIG_MBEDTLS_ECP_C") is (False if ecp_off else None)
    assert (
        "esp-tls" in CORE.data[KEY_ESP32][KEY_EXCLUDE_COMPONENTS]
    ) is esp_tls_excluded


@pytest.mark.parametrize("variant", ["s2", "s3", "c5", "c61", "h4", "p4", "s31"])
def test_execute_from_psram_sdkconfig(
    variant: str,
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Test that execute_from_psram sets the correct sdkconfig option on each variant that has it."""
    generate_main(component_config_path(f"execute_from_psram_{variant}.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig.get("CONFIG_SPIRAM_XIP_FROM_PSRAM") is True
    assert "CONFIG_SPIRAM_FETCH_INSTRUCTIONS" not in sdkconfig
    assert "CONFIG_SPIRAM_RODATA" not in sdkconfig


def test_nvs_encryption_sdkconfig(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test that nvs_encryption sets the HMAC scheme sdkconfig options."""
    generate_main(component_config_path("nvs_encryption_s3.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig.get("CONFIG_NVS_ENCRYPTION") is True
    assert sdkconfig.get("CONFIG_NVS_SEC_KEY_PROTECT_USING_HMAC") is True
    assert sdkconfig.get("CONFIG_NVS_SEC_HMAC_EFUSE_KEY_ID") == 0
    # The permanent/irreversible eFuse burn is warned about at config time.
    assert "PERMANENT and IRREVERSIBLE" in caplog.text


@pytest.mark.parametrize(
    ("fixture", "multi_key", "idf_on_update"),
    [
        # Externally-signed RSA with a declared trusted-key list hands
        # verification to ESPHome's multi-key verifier, so IDF's single-block
        # on-update check must be OFF. It defaults ON under
        # SECURE_SIGNED_APPS_NO_SECURE_BOOT, so it has to be set to False
        # explicitly -- not merely omitted.
        ("signed_ota_verification_keys_s3.yaml", True, False),
        # Externally-signed RSA without a trusted-key list has no trust anchor,
        # so it falls back to IDF's built-in check.
        ("signed_ota_external_rsa_s3.yaml", False, True),
        # Build-time signing and the other schemes keep IDF's check.
        ("signed_ota_signing_key_s3.yaml", False, True),
        ("signed_ota_ecdsa256_c6.yaml", False, True),
        ("signed_ota_ecdsa_v1.yaml", False, True),
    ],
)
def test_signed_ota_verification_sdkconfig(
    fixture: str,
    multi_key: bool,
    idf_on_update: bool,
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Only external RSA disables IDF's on-update check and uses ESPHome's verifier."""
    generate_main(component_config_path(fixture))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    # The padded, externally-signable image is always produced.
    assert sdkconfig.get("CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT") is True
    # Explicit value (never left to the Kconfig default) decides who verifies.
    assert (
        sdkconfig.get("CONFIG_SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT") is idf_on_update
    )
    defines = {define.name for define in CORE.defines}
    assert ("USE_OTA_SIGNED_VERIFICATION_MULTI_KEY" in defines) is multi_key
    if multi_key:
        # The padding / reserved signature sector the verifier depends on keys
        # off the RSA scheme symbol, not the hidden CONFIG_SECURE_SIGNED_APPS
        # (which the explicit `n` above drives to n). Pin the real dependency.
        assert sdkconfig.get("CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME") is True
        # The compiled-in trust anchor: the fixture lists one key.
        define_values = {define.name: str(define.value) for define in CORE.defines}
        assert define_values["OTA_TRUSTED_KEY_COUNT"] == "1"
        assert "OTA_TRUSTED_KEY_DIGESTS" in define_values


@pytest.mark.parametrize(
    ("fixture", "expect_warning"),
    [
        ("psram_quad_gpio34.yaml", False),
        ("psram_octal_gpio34.yaml", True),
        ("psram_octal_disabled_gpio34.yaml", False),
    ],
)
def test_s3_psram_pin_warning_only_for_octal(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    caplog: pytest.LogCaptureFixture,
    fixture: str,
    expect_warning: bool,
) -> None:
    """GPIO33-37 are only used by the PSRAM interface in octal mode.

    Using such a pin must only warn when octal PSRAM is configured; on quad
    PSRAM the pins are free and warning would be a false positive (#16857).
    """
    with caplog.at_level("WARNING"):
        generate_main(component_config_path(fixture))
    warned = "GPIO34 is used by the PSRAM interface in octal mode" in caplog.text
    assert warned == expect_warning


def test_ignore_pin_validation_error_on_clean_pin_warns(
    set_core_config: SetCoreConfigCallable,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A pin that passes validation but sets `ignore_pin_validation_error: true`
    should log a warning nudging the user to remove the flag, and not raise."""
    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: VARIANT_ESP32}
    )

    pin = {CONF_NUMBER: 4, CONF_IGNORE_PIN_VALIDATION_ERROR: True}
    with caplog.at_level("WARNING"):
        result = validate_gpio_pin(pin)

    assert result[CONF_NUMBER] == 4
    assert "GPIO4 has no validation errors to ignore" in caplog.text


def test_ignore_pin_validation_error_on_dirty_pin_suppresses(
    set_core_config: SetCoreConfigCallable,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A pin that fails validation with `ignore_pin_validation_error: true` should
    log the suppression warning and not raise (existing behavior)."""
    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: VARIANT_ESP32}
    )

    # GPIO6 is a flash pin on ESP32 -> pin_validation raises cv.Invalid
    pin = {CONF_NUMBER: 6, CONF_IGNORE_PIN_VALIDATION_ERROR: True}
    with caplog.at_level("WARNING"):
        result = validate_gpio_pin(pin)

    assert result[CONF_NUMBER] == 6
    assert "Ignoring validation error on pin 6" in caplog.text


def test_dirty_pin_without_ignore_flag_raises(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """A pin that fails validation without the ignore flag should still raise."""
    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: VARIANT_ESP32}
    )

    pin = {CONF_NUMBER: 6, CONF_IGNORE_PIN_VALIDATION_ERROR: False}
    with pytest.raises(cv.Invalid, match="flash interface"):
        validate_gpio_pin(pin)


def test_clean_pin_without_ignore_flag_does_not_warn(
    set_core_config: SetCoreConfigCallable,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A clean pin without the ignore flag should pass silently."""
    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: VARIANT_ESP32}
    )

    pin = {CONF_NUMBER: 4, CONF_IGNORE_PIN_VALIDATION_ERROR: False}
    with caplog.at_level("WARNING"):
        result = validate_gpio_pin(pin)

    assert result[CONF_NUMBER] == 4
    assert "has no validation errors to ignore" not in caplog.text


def test_execute_from_psram_disabled_sdkconfig(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Test that without execute_from_psram, no XIP sdkconfig options are set."""
    generate_main(component_config_path("execute_from_psram_disabled.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert "CONFIG_SPIRAM_FETCH_INSTRUCTIONS" not in sdkconfig
    assert "CONFIG_SPIRAM_RODATA" not in sdkconfig
    assert "CONFIG_SPIRAM_XIP_FROM_PSRAM" not in sdkconfig


def test_platformio_idf_enables_reproducible_build(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Test PlatformIO ESP-IDF builds enable reproducible app metadata."""
    generate_main(component_config_path("reproducible_build.yaml"))

    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig.get("CONFIG_APP_REPRODUCIBLE_BUILD") is True


def test_platformio_arduino_enables_reproducible_build(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Test PlatformIO Arduino builds enable reproducible app metadata."""
    generate_main(component_config_path("reproducible_build_arduino.yaml"))

    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig.get("CONFIG_APP_REPRODUCIBLE_BUILD") is True


@pytest.mark.parametrize(
    "config_file", ["reproducible_build.yaml", "reproducible_build_arduino.yaml"]
)
def test_file_macro_is_basename_only(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
) -> None:
    """__FILE__ becomes the basename; every supported IDF ships a GCC 12 toolchain."""
    generate_main(component_config_path(config_file))

    assert "-D__FILE__=__FILE_NAME__" in CORE.build_flags
    assert "-Wno-builtin-macro-redefined" in CORE.build_flags


@pytest.mark.parametrize(
    ("framework", "version", "message"),
    [
        ("esp-idf", "5.2.6", r"Only ESP-IDF 5\.4\.3\+ is supported"),
        ("esp-idf", "5.3.2", r"Only ESP-IDF 5\.4\.3\+ is supported"),
        ("esp-idf", "5.4.2", r"Only ESP-IDF 5\.4\.3\+ is supported"),
        ("arduino", "3.2.1", r"Only Arduino 3\.3\+ is supported"),
    ],
)
def test_framework_before_esp_idf_5_4_3_is_rejected(
    set_core_config: SetCoreConfigCallable, framework: str, version: str, message: str
) -> None:
    """ESP-IDF 5.4.2 and Arduino 3.2 (built on 5.4.2) are below the minimum."""
    set_core_config(PlatformFramework.ESP32_IDF)
    from esphome.components.esp32 import CONFIG_SCHEMA

    with pytest.raises(cv.Invalid, match=message):
        CONFIG_SCHEMA(
            {
                "variant": "esp32",
                "board": "esp32dev",
                "framework": {"type": framework, "version": version},
            }
        )


@pytest.mark.parametrize(
    ("framework", "version"), [("esp-idf", "5.4.3"), ("arduino", "3.3.0")]
)
def test_framework_minimum_is_accepted(
    set_core_config: SetCoreConfigCallable, framework: str, version: str
) -> None:
    """The lowest supported ESP-IDF and Arduino versions pass validation."""
    set_core_config(PlatformFramework.ESP32_IDF)
    from esphome.components.esp32 import CONFIG_SCHEMA

    config = CONFIG_SCHEMA(
        {
            "variant": "esp32",
            "board": "esp32dev",
            "framework": {"type": framework, "version": version},
        }
    )
    assert str(config["framework"]["version"]) == version


def test_native_idf_enables_reproducible_build(
    component_config_path: Callable[[str], Path],
) -> None:
    """Test native ESP-IDF builds enable reproducible app metadata."""
    from esphome.__main__ import generate_cpp_contents
    from esphome.config import read_config

    CORE.config_path = component_config_path("reproducible_build.yaml")
    CORE.config = read_config({})
    CORE.toolchain = Toolchain.ESP_IDF
    generate_cpp_contents(CORE.config)

    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig.get("CONFIG_APP_REPRODUCIBLE_BUILD") is True


def test_flash_mode_sets_sdkconfig_and_pio_option(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """flash_mode/flash_frequency select the esptool flash parameters on both backends."""
    generate_main(component_config_path("flash_mode_idf.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig.get("CONFIG_ESPTOOLPY_FLASHMODE_QIO") is True
    assert sdkconfig.get("CONFIG_ESPTOOLPY_FLASHFREQ_80M") is True
    assert sdkconfig.get("CONFIG_ESPTOOLPY_OCT_FLASH") is False
    assert CORE.platformio_options.get("board_build.flash_mode") == "qio"
    assert CORE.platformio_options.get("board_build.f_flash") == "80000000L"


@pytest.mark.parametrize(
    ("config_file", "enabled"),
    [
        pytest.param("flash_chip_gd.yaml", "CONFIG_SPI_FLASH_SUPPORT_GD_CHIP", id="gd"),
        pytest.param("flash_chip_generic.yaml", None, id="generic"),
        pytest.param(
            "flash_chip_mxic_opi_s3.yaml",
            "CONFIG_SPI_FLASH_SUPPORT_MXIC_OPI_CHIP",
            id="mxic_opi_s3",
        ),
    ],
)
def test_flash_chip_keeps_one_vendor_driver(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    enabled: str | None,
) -> None:
    """flash_chip enables only the chosen vendor driver."""
    generate_main(component_config_path(config_file))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    vendors = {
        k: v for k, v in sdkconfig.items() if k.startswith("CONFIG_SPI_FLASH_SUPPORT_")
    }
    assert vendors == {flag: flag == enabled for flag in ESP32_FLASH_CHIPS.values()}


def test_flash_chip_unset_keeps_idf_defaults(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Without flash_chip every vendor driver stays at its ESP-IDF default."""
    generate_main(component_config_path("flash_mode_default.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert not any(key.startswith("CONFIG_SPI_FLASH_SUPPORT_") for key in sdkconfig)


def test_flash_mode_opi_enables_octal_flash(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """flash_mode: opi needs the octal flash switch or ESP-IDF ignores the mode."""
    generate_main(component_config_path("flash_mode_opi_s3.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig.get("CONFIG_ESPTOOLPY_FLASHMODE_OPI") is True
    assert sdkconfig.get("CONFIG_ESPTOOLPY_OCT_FLASH") is True


def test_flash_mode_unset_leaves_defaults(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Without flash_mode the board/sdkconfig defaults stay untouched."""
    generate_main(component_config_path("flash_mode_default.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert not any(key.startswith("CONFIG_ESPTOOLPY_FLASHMODE_") for key in sdkconfig)
    assert not any(key.startswith("CONFIG_ESPTOOLPY_FLASHFREQ_") for key in sdkconfig)
    assert "board_build.flash_mode" not in CORE.platformio_options
    assert "board_build.f_flash" not in CORE.platformio_options


@pytest.mark.parametrize(
    ("framework", "net", "preset", "expected"),
    [
        # --- IDF: single-interface cases (must match pre-refactor behavior) ---
        pytest.param(
            PlatformFramework.ESP32_IDF,
            NetworkSdkconfigData(wifi=True),
            {},
            {
                "CONFIG_ESP_WIFI_SOFTAP_SUPPORT": False,
                "CONFIG_LWIP_DHCPS": False,
            },
            id="idf_wifi_no_ap",
        ),
        pytest.param(
            PlatformFramework.ESP32_IDF,
            NetworkSdkconfigData(wifi=True, wifi_ap=True),
            {},
            {},
            id="idf_wifi_ap_leaves_softap_dhcps",
        ),
        pytest.param(
            PlatformFramework.ESP32_IDF,
            NetworkSdkconfigData(ethernet=True),
            {},
            {
                "CONFIG_ESP_WIFI_ENABLED": False,
                "CONFIG_ESP_COEX_SW_COEXIST_ENABLE": False,
            },
            id="idf_ethernet_only",
        ),
        pytest.param(
            PlatformFramework.ESP32_IDF,
            NetworkSdkconfigData(wifi=True, bluetooth=True, software_coexistence=True),
            {},
            {
                "CONFIG_BT_ENABLED": True,
                "CONFIG_BT_BLE_42_FEATURES_SUPPORTED": True,
                "CONFIG_BT_BLE_50_FEATURES_SUPPORTED": False,
                "CONFIG_ESP_COEX_SW_COEXIST_ENABLE": True,
                "CONFIG_ESP_WIFI_SOFTAP_SUPPORT": False,
                "CONFIG_LWIP_DHCPS": False,
            },
            id="idf_wifi_ble_tracker_coexistence",
        ),
        # --- IDF: user sdkconfig_options always win ---
        pytest.param(
            PlatformFramework.ESP32_IDF,
            NetworkSdkconfigData(wifi=True),
            {"CONFIG_ESP_WIFI_SOFTAP_SUPPORT": True},
            {
                "CONFIG_ESP_WIFI_SOFTAP_SUPPORT": True,
                "CONFIG_LWIP_DHCPS": False,
            },
            id="idf_user_override_wins",
        ),
        # --- IDF: user advanced enable_lwip_dhcp_server: false, even with AP ---
        pytest.param(
            PlatformFramework.ESP32_IDF,
            NetworkSdkconfigData(
                wifi=True, wifi_ap=True, enable_lwip_dhcp_server=False
            ),
            {},
            {"CONFIG_LWIP_DHCPS": False},
            id="idf_user_disables_dhcps_with_ap",
        ),
        # --- IDF: WiFi + Ethernet coexist (the multi-interface unlock) ---
        pytest.param(
            PlatformFramework.ESP32_IDF,
            NetworkSdkconfigData(wifi=True, ethernet=True),
            {},
            {
                "CONFIG_ESP_WIFI_SOFTAP_SUPPORT": False,
                "CONFIG_LWIP_DHCPS": False,
            },
            id="idf_wifi_and_ethernet_keeps_wifi_enabled",
        ),
        # --- Arduino: SoftAP/DHCPS disable is IDF-only ---
        pytest.param(
            PlatformFramework.ESP32_ARDUINO,
            NetworkSdkconfigData(wifi=True),
            {},
            {},
            id="arduino_wifi_no_ap_untouched",
        ),
        pytest.param(
            PlatformFramework.ESP32_ARDUINO,
            NetworkSdkconfigData(ethernet=True),
            {},
            {
                "CONFIG_ESP_WIFI_ENABLED": False,
                "CONFIG_ESP_COEX_SW_COEXIST_ENABLE": False,
            },
            id="arduino_ethernet_only_disables_wifi",
        ),
        # --- Arduino + Ethernet: DHCPS stays available even if user disabled it ---
        pytest.param(
            PlatformFramework.ESP32_ARDUINO,
            NetworkSdkconfigData(ethernet=True, enable_lwip_dhcp_server=False),
            {},
            {
                "CONFIG_ESP_WIFI_ENABLED": False,
                "CONFIG_ESP_COEX_SW_COEXIST_ENABLE": False,
            },
            id="arduino_ethernet_dhcps_exclusion",
        ),
    ],
)
def test_reconcile_network_sdkconfig(
    set_core_config: SetCoreConfigCallable,
    framework: PlatformFramework,
    net: NetworkSdkconfigData,
    preset: dict[str, Any],
    expected: dict[str, Any],
) -> None:
    """The FINAL-priority reconciler resolves WiFi/Ethernet/Bluetooth/coexistence
    sdkconfig flags from the requests recorded in NetworkSdkconfigData."""
    set_core_config(framework)
    CORE.data[KEY_ESP32] = {
        KEY_SDKCONFIG_OPTIONS: dict(preset),
        KEY_NETWORK_SDKCONFIG: net,
    }

    asyncio.run(_reconcile_network_sdkconfig())

    assert CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS] == expected


@pytest.mark.parametrize(
    ("requires", "fatfs_required", "disables", "preset", "expected"),
    [
        # Nothing required and every disable_* flag off (NOT the shipped defaults, which
        # disable everything): VFS enabled, FATFS left untouched entirely.
        pytest.param(
            {},
            False,
            (False, False, False, False),
            {},
            {
                "CONFIG_VFS_SUPPORT_TERMIOS": True,
                "CONFIG_VFS_SUPPORT_SELECT": True,
                "CONFIG_VFS_SUPPORT_DIR": True,
            },
            id="nothing_disabled_nothing_required",
        ),
        # The shipped out-of-the-box path: every disable_* flag defaults to True and nothing
        # is required -- VFS off, FATFS at the smallest footprint (8.3 names, one volume).
        pytest.param(
            {},
            False,
            (True, True, True, True),
            {},
            {
                "CONFIG_VFS_SUPPORT_TERMIOS": False,
                "CONFIG_VFS_SUPPORT_SELECT": False,
                "CONFIG_VFS_SUPPORT_DIR": False,
                "CONFIG_FATFS_LFN_NONE": True,
                "CONFIG_FATFS_VOLUME_COUNT": 1,
            },
            id="all_disabled_fatfs_fallback",
        ),
        # A component's require_* beats the user's disable_* flag for every VFS feature.
        pytest.param(
            {
                KEY_VFS_TERMIOS_REQUIRED: True,
                KEY_VFS_SELECT_REQUIRED: True,
                KEY_VFS_DIR_REQUIRED: True,
            },
            False,
            (True, True, True, False),
            {},
            {
                "CONFIG_VFS_SUPPORT_TERMIOS": True,
                "CONFIG_VFS_SUPPORT_SELECT": True,
                "CONFIG_VFS_SUPPORT_DIR": True,
            },
            id="require_beats_disable",
        ),
        # A user sdkconfig_options preset wins over a require (the set_opt guard).
        pytest.param(
            {KEY_VFS_SELECT_REQUIRED: True},
            False,
            (False, False, False, False),
            {"CONFIG_VFS_SUPPORT_SELECT": False},
            {
                "CONFIG_VFS_SUPPORT_TERMIOS": True,
                "CONFIG_VFS_SUPPORT_SELECT": False,
                "CONFIG_VFS_SUPPORT_DIR": True,
            },
            id="user_preset_wins_over_require",
        ),
        # require_fatfs() with no user preset: long filenames on the stack, 255 chars,
        # four volumes, one shared sector buffer per volume and 512 byte sectors.
        pytest.param(
            {},
            True,
            (False, False, False, False),
            {},
            {
                "CONFIG_VFS_SUPPORT_TERMIOS": True,
                "CONFIG_VFS_SUPPORT_SELECT": True,
                "CONFIG_VFS_SUPPORT_DIR": True,
                "CONFIG_FATFS_LFN_NONE": False,
                "CONFIG_FATFS_LFN_STACK": True,
                "CONFIG_FATFS_MAX_LFN": 255,
                "CONFIG_FATFS_VOLUME_COUNT": 4,
                "CONFIG_FATFS_PER_FILE_CACHE": False,
                "CONFIG_WL_SECTOR_SIZE_4096": False,
                "CONFIG_WL_SECTOR_SIZE_512": True,
                "CONFIG_FATFS_API_ENCODING_UTF_8": True,
            },
            id="fatfs_required_defaults",
        ),
        # CONFIG_FATFS_LONG_FILENAMES is a Kconfig choice: a user picking any member
        # (here LFN_STACK) leaves the whole group untouched -- no second =y in the choice.
        pytest.param(
            {},
            True,
            (False, False, False, False),
            {"CONFIG_FATFS_LFN_STACK": "y"},
            {
                "CONFIG_VFS_SUPPORT_TERMIOS": True,
                "CONFIG_VFS_SUPPORT_SELECT": True,
                "CONFIG_VFS_SUPPORT_DIR": True,
                "CONFIG_FATFS_LFN_STACK": "y",
                "CONFIG_FATFS_VOLUME_COUNT": 4,
                "CONFIG_FATFS_PER_FILE_CACHE": False,
                "CONFIG_WL_SECTOR_SIZE_4096": False,
                "CONFIG_WL_SECTOR_SIZE_512": True,
                "CONFIG_FATFS_API_ENCODING_UTF_8": True,
            },
            id="fatfs_user_lfn_stack_untouched",
        ),
        # disable_fatfs (the shipped default) with a user LFN pick: the choice group is the
        # user's -- no LFN_NONE=y written next to their member, only the volume fallback.
        pytest.param(
            {},
            False,
            (False, False, False, True),
            {"CONFIG_FATFS_LFN_HEAP": "y"},
            {
                "CONFIG_VFS_SUPPORT_TERMIOS": True,
                "CONFIG_VFS_SUPPORT_SELECT": True,
                "CONFIG_VFS_SUPPORT_DIR": True,
                "CONFIG_FATFS_LFN_HEAP": "y",
                "CONFIG_FATFS_VOLUME_COUNT": 1,
            },
            id="disable_fatfs_user_lfn_untouched",
        ),
        # Same for an explicit LFN_NONE preset: the group is the user's, only the volume
        # count default is added.
        pytest.param(
            {},
            True,
            (False, False, False, False),
            {"CONFIG_FATFS_LFN_NONE": "y"},
            {
                "CONFIG_VFS_SUPPORT_TERMIOS": True,
                "CONFIG_VFS_SUPPORT_SELECT": True,
                "CONFIG_VFS_SUPPORT_DIR": True,
                "CONFIG_FATFS_LFN_NONE": "y",
                "CONFIG_FATFS_VOLUME_COUNT": 4,
                "CONFIG_FATFS_PER_FILE_CACHE": False,
                "CONFIG_WL_SECTOR_SIZE_4096": False,
                "CONFIG_WL_SECTOR_SIZE_512": True,
                "CONFIG_FATFS_API_ENCODING_UTF_8": True,
            },
            id="fatfs_user_lfn_none_untouched",
        ),
    ],
)
def test_reconcile_vfs_fatfs_sdkconfig(
    set_core_config: SetCoreConfigCallable,
    requires: dict[str, bool],
    fatfs_required: bool,
    disables: tuple[bool, bool, bool, bool],
    preset: dict[str, Any],
    expected: dict[str, Any],
) -> None:
    """The FINAL-priority reconciler resolves the VFS feature flags and the FATFS
    defaults from the recorded require_* calls, with user sdkconfig_options winning
    and the LFN Kconfig choice treated as one group."""
    set_core_config(PlatformFramework.ESP32_IDF)
    CORE.data[KEY_ESP32] = {KEY_SDKCONFIG_OPTIONS: dict(preset)}
    if fatfs_required:
        CORE.data[KEY_ESP32][KEY_FATFS_REQUIRED] = True
    for key, value in requires.items():
        CORE.data[key] = value

    asyncio.run(_reconcile_vfs_fatfs_sdkconfig(*disables))

    assert CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS] == expected


def test_network_wifi_only_reconciles_end_to_end(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """End-to-end: codegen for an ESP-IDF WiFi (no AP) config runs the reconciler
    after wifi's request_wifi(), disabling SoftAP support and the DHCP server."""
    generate_main(component_config_path("network_wifi_only.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig.get("CONFIG_ESP_WIFI_SOFTAP_SUPPORT") is False
    assert sdkconfig.get("CONFIG_LWIP_DHCPS") is False
    # request_wifi() also puts the WiFi components back in the build set;
    # esp_phy stays excluded, IDF requirement expansion pulls it back.
    excluded = CORE.data[KEY_ESP32][KEY_EXCLUDE_COMPONENTS]
    assert "esp_wifi" not in excluded
    assert "wpa_supplicant" not in excluded
    assert "esp_phy" in excluded
    # With wifi (no AP) mdns keeps only its predefined STA interface.
    assert sdkconfig.get("CONFIG_MDNS_PREDEF_NETIF_STA") is True
    assert sdkconfig.get("CONFIG_MDNS_PREDEF_NETIF_AP") is False
    # WiFi stack stays enabled (no ethernet) and no Bluetooth requested.
    assert "CONFIG_ESP_WIFI_ENABLED" not in sdkconfig
    assert "CONFIG_BT_ENABLED" not in sdkconfig


def test_network_ethernet_only_reconciles_end_to_end(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """End-to-end: ethernet's request_ethernet() makes the reconciler disable the
    WiFi stack and coexistence when WiFi is absent."""
    generate_main(component_config_path("network_ethernet_only.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig.get("CONFIG_ESP_WIFI_ENABLED") is False
    assert sdkconfig.get("CONFIG_ESP_COEX_SW_COEXIST_ENABLE") is False
    # The whole radio stack stays out of the build set as well.
    excluded = CORE.data[KEY_ESP32][KEY_EXCLUDE_COMPONENTS]
    assert {"esp_wifi", "wpa_supplicant", "esp_phy", "esp_coex", "bt"} <= excluded
    # Without wifi, mdns drops its predefined STA/AP interfaces.
    assert sdkconfig.get("CONFIG_MDNS_PREDEF_NETIF_STA") is False
    assert sdkconfig.get("CONFIG_MDNS_PREDEF_NETIF_AP") is False


def test_network_wifi_ble_coexistence_reconciles_end_to_end(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """End-to-end: WiFi + esp32_ble_tracker software_coexistence resolves to
    BT enabled and coexistence on, with SoftAP/DHCP server dropped (no AP)."""
    generate_main(component_config_path("network_wifi_ble_coexistence.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig.get("CONFIG_BT_ENABLED") is True
    assert sdkconfig.get("CONFIG_BT_BLE_42_FEATURES_SUPPORTED") is True
    assert sdkconfig.get("CONFIG_BT_BLE_50_FEATURES_SUPPORTED") is False
    assert sdkconfig.get("CONFIG_ESP_COEX_SW_COEXIST_ENABLE") is True
    assert sdkconfig.get("CONFIG_ESP_WIFI_SOFTAP_SUPPORT") is False
    assert sdkconfig.get("CONFIG_LWIP_DHCPS") is False
    # WiFi present alongside BT -> WiFi stack must stay enabled.
    assert "CONFIG_ESP_WIFI_ENABLED" not in sdkconfig


def test_network_wifi_ethernet_priority_keeps_wifi_enabled(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """End-to-end: with both WiFi and Ethernet declared under network: priority:,
    the reconciler must NOT disable the WiFi stack or coexistence (the
    multi-interface case unlocked by composing network priority with the
    sdkconfig reconciler)."""
    generate_main(component_config_path("network_wifi_ethernet_priority.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert "CONFIG_ESP_WIFI_ENABLED" not in sdkconfig
    assert "CONFIG_ESP_COEX_SW_COEXIST_ENABLE" not in sdkconfig
    # WiFi has no AP here, so SoftAP/DHCP server are still dropped.
    assert sdkconfig.get("CONFIG_ESP_WIFI_SOFTAP_SUPPORT") is False
    assert sdkconfig.get("CONFIG_LWIP_DHCPS") is False


def test_esp32_build_internals_are_yaml_only() -> None:
    """ESP32 raw framework / build inputs are ``YAML_ONLY``.

    The framework block's PlatformIO package pins, raw ESP-IDF
    sdkconfig options, the low-level ``advanced`` block, extra IDF
    component sources, plus the partition table and toolchain override
    on the main schema are build internals — never UI form fields.
    User-facing choices (framework type/version, board, variant, …)
    stay on the main form.
    """
    from esphome.components.esp32 import CONFIG_SCHEMA, FRAMEWORK_SCHEMA

    fw_markers = {str(k): k for k in FRAMEWORK_SCHEMA.schema}
    for field in (
        "release",
        "source",
        "platform_version",
        "sdkconfig_options",
        "advanced",
        "components",
    ):
        assert fw_markers[field].visibility is cv.Visibility.YAML_ONLY, field
    # Framework type/version remain user-facing.
    assert fw_markers["type"].visibility is None
    assert fw_markers["version"].visibility is None

    main_markers = {str(k): k for k in CONFIG_SCHEMA.validators[0].schema}
    assert main_markers["partitions"].visibility is cv.Visibility.YAML_ONLY
    # toolchain is a real but rarely-touched override -> advanced disclosure.
    assert main_markers["toolchain"].visibility is cv.Visibility.ADVANCED
    assert main_markers["board"].visibility is None
    assert main_markers["flash_size"].visibility is None


def test_downgrade_protection_passes_with_numeric_version_and_signing() -> None:
    assert _ota_downgrade_protection_errors("1.2.3", signed_ota_enabled=True) == []


def test_downgrade_protection_accepts_calendar_version() -> None:
    assert _ota_downgrade_protection_errors("2024.12.0", signed_ota_enabled=True) == []


def test_downgrade_protection_requires_project_version() -> None:
    errs = _ota_downgrade_protection_errors(None, signed_ota_enabled=True)
    assert len(errs) == 1
    assert "version" in str(errs[0])


def test_downgrade_protection_rejects_non_numeric_version() -> None:
    errs = _ota_downgrade_protection_errors("1.0-beta", signed_ota_enabled=True)
    assert len(errs) == 1
    assert "dotted-numeric" in str(errs[0])


def test_downgrade_protection_requires_signed_ota() -> None:
    errs = _ota_downgrade_protection_errors("1.2.3", signed_ota_enabled=False)
    assert len(errs) == 1
    assert "signed_ota_verification" in str(errs[0])


def test_downgrade_protection_reports_all_unmet_requirements() -> None:
    # No project version and no signing -> two distinct errors.
    errs = _ota_downgrade_protection_errors(None, signed_ota_enabled=False)
    assert len(errs) == 2


@pytest.mark.parametrize(
    "config",
    [
        # V2 schemes: signing key (sign during build) or no key at all
        # (external signing; the public key travels in the signature block).
        {"signing_scheme": "rsa3072", "signing_key": "key.pem"},
        {"signing_scheme": "rsa3072"},
        {"signing_scheme": "ecdsa256", "signing_key": "key.pem"},
        {"signing_scheme": "ecdsa256"},
        # V1 ECDSA: exactly one of signing key / verification key.
        {"signing_scheme": "ecdsa_v1", "signing_key": "key.pem"},
        {"signing_scheme": "ecdsa_v1", "verification_key": "key.bin"},
        # External RSA with a compiled-in trusted-key list (digests).
        {"signing_scheme": "rsa3072", "verification_keys": ["ab" * 32]},
        {"signing_scheme": "rsa3072", "verification_keys": ["ab" * 32, "cd" * 32]},
    ],
)
def test_signed_ota_keys_valid_combinations(config: dict) -> None:
    from esphome.components.esp32 import _validate_signed_ota_keys

    assert _validate_signed_ota_keys(config) is config


@pytest.mark.parametrize("value", [None, {}])
def test_signed_ota_bare_block_selects_v2_external_signing(value: dict | None) -> None:
    """A bare `signed_ota_verification:` block is valid: the default V2
    scheme embeds the public key in the signature block, so verifying
    externally-signed binaries needs no keys in the config."""
    from esphome.components.esp32 import _validate_signed_ota_verification

    config = _validate_signed_ota_verification(value)
    assert config == {"signing_scheme": "rsa3072"}


@pytest.mark.parametrize(
    ("config", "match"),
    [
        # A verification key is meaningless with the V2 schemes -- the public
        # key is embedded in each image's signature block.
        (
            {"signing_scheme": "rsa3072", "verification_key": "key.bin"},
            "only used with signing scheme 'ecdsa_v1'",
        ),
        (
            {"signing_scheme": "ecdsa256", "verification_key": "key.bin"},
            "only used with signing scheme 'ecdsa_v1'",
        ),
        # V1 ECDSA needs a key either way.
        (
            {"signing_scheme": "ecdsa_v1"},
            "Signing scheme 'ecdsa_v1' requires either",
        ),
        # Never both keys at once.
        (
            {
                "signing_scheme": "rsa3072",
                "signing_key": "key.pem",
                "verification_key": "key.bin",
            },
            "not both",
        ),
        (
            {
                "signing_scheme": "ecdsa_v1",
                "signing_key": "key.pem",
                "verification_key": "key.bin",
            },
            "not both",
        ),
        # A trusted-key list only applies to external RSA.
        (
            {"signing_scheme": "ecdsa256", "verification_keys": ["ab" * 32]},
            "only used with signing scheme 'rsa3072'",
        ),
        # Can't both auto-sign and verify against a fixed trusted set.
        (
            {
                "signing_scheme": "rsa3072",
                "signing_key": "key.pem",
                "verification_keys": ["ab" * 32],
            },
            "cannot be combined with",
        ),
        # The singular V1 key and the RSA trusted-key list are mutually exclusive.
        (
            {
                "signing_scheme": "rsa3072",
                "verification_key": "key.bin",
                "verification_keys": ["ab" * 32],
            },
            "at most one",
        ),
        # Duplicate trusted keys are rejected.
        (
            {"signing_scheme": "rsa3072", "verification_keys": ["ab" * 32, "ab" * 32]},
            "must be unique",
        ),
    ],
)
def test_signed_ota_keys_invalid_combinations(config: dict, match: str) -> None:
    from esphome.components.esp32 import _validate_signed_ota_keys

    with pytest.raises(cv.Invalid, match=match):
        _validate_signed_ota_keys(config)


def test_sbv2_rsa_key_digest_known_answer() -> None:
    """The compiled-in trust anchor is the block-format digest the device
    computes per signature block; pin it to espsecure's known output for the
    shipped dummy key so a future change to the derivation can't drift silently.
    """
    from esphome.components.esp32 import _sbv2_rsa_key_digest

    key = (
        Path(__file__).parent.parent.parent
        / "components"
        / "esp32"
        / "dummy_signing_key.pem"
    )
    assert (
        _sbv2_rsa_key_digest(key).hex()
        == "957671f5ec1b55b3fb1d32c5525a68d3b8c33847922daddb4feefe64cd679f65"
    )


def test_validate_trusted_key_hex_forms() -> None:
    """The digest-input branch: the same key as an uppercase 64-hex digest
    normalizes to the PEM-derived value (the two forms are interchangeable), and
    a mangled digest fails clearly instead of as a missing file.
    """
    from esphome.components.esp32 import _sbv2_rsa_key_digest, _validate_trusted_key

    key = (
        Path(__file__).parent.parent.parent
        / "components"
        / "esp32"
        / "dummy_signing_key.pem"
    )
    pem_digest = _sbv2_rsa_key_digest(key).hex()
    assert _validate_trusted_key(pem_digest.upper()) == pem_digest
    for bad in (pem_digest[:-1], "0x" + pem_digest):
        with pytest.raises(cv.Invalid, match="64 hex"):
            _validate_trusted_key(bad)
    # An unquoted 0x.../all-digit digest reaches the validator as a YAML int.
    with pytest.raises(cv.Invalid, match="Quote the digest"):
        _validate_trusted_key(0x957671F5EC1B55B3)


@pytest.mark.parametrize(
    ("value", "expected"),
    [
        # Full x.y.z versions are rewritten into pioarduino release URLs
        (
            "55.3.30",
            "https://github.com/pioarduino/platform-espressif32/releases/download/55.03.30/platform-espressif32.zip",
        ),
        (
            "55.3.31-2",
            "https://github.com/pioarduino/platform-espressif32/releases/download/55.03.31-2/platform-espressif32.zip",
        ),
        # Non-version values pass through untouched
        (
            "https://github.com/pioarduino/platform-espressif32.git#develop",
            "https://github.com/pioarduino/platform-espressif32.git#develop",
        ),
    ],
)
def test_parse_pio_platform_version(value: str, expected: str) -> None:
    from esphome.components.esp32 import _parse_pio_platform_version

    assert _parse_pio_platform_version(value) == expected


def test_esp32_s31_gpio_validation(
    set_core_config: SetCoreConfigCallable,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """S31: GPIO26-28/30-32 are reserved for the SPI flash interface, GPIO29
    and GPIO41 do not exist, GPIO35 is a normal pin, and GPIO36 is a
    strapping pin."""
    from esphome.components.esp32.gpio import validate_supports
    from esphome.const import CONF_INPUT, CONF_MODE, CONF_OPEN_DRAIN, CONF_OUTPUT

    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: VARIANT_ESP32S31}
    )

    input_mode = {CONF_INPUT: True, CONF_OUTPUT: False, CONF_OPEN_DRAIN: False}

    # Not reserved; a normal GPIO
    pin = {CONF_NUMBER: 35, CONF_IGNORE_PIN_VALIDATION_ERROR: False}
    assert validate_gpio_pin(pin)[CONF_NUMBER] == 35

    # Reserved for the SPI flash interface, but can be bypassed with
    # ignore_pin_validation_error
    for num in (26, 27, 28, 30, 31, 32):
        with pytest.raises(cv.Invalid, match=f"GPIO{num} is reserved"):
            validate_gpio_pin(
                {CONF_NUMBER: num, CONF_IGNORE_PIN_VALIDATION_ERROR: False}
            )
        pin = {CONF_NUMBER: num, CONF_IGNORE_PIN_VALIDATION_ERROR: True}
        assert validate_gpio_pin(pin)[CONF_NUMBER] == num

    for num in (29, 41):
        with pytest.raises(cv.Invalid, match=f"GPIO{num} does not exist"):
            validate_gpio_pin(
                {CONF_NUMBER: num, CONF_IGNORE_PIN_VALIDATION_ERROR: False}
            )
        # Also rejected in validate_supports so ignore_pin_validation_error
        # cannot bypass it
        with pytest.raises(cv.Invalid, match=f"GPIO{num} does not exist"):
            validate_supports({CONF_NUMBER: num, CONF_MODE: input_mode})

    pin = {CONF_NUMBER: 36, CONF_MODE: input_mode}
    with caplog.at_level("WARNING"):
        validate_supports(pin)
    assert "GPIO36 is a strapping pin" in caplog.text


_INPUT_ONLY_SETTINGS = (
    (CONF_OUTPUT, "does not support output pin mode"),
    (CONF_PULLUP, "does not support pullups"),
    (CONF_PULLDOWN, "does not support pulldowns"),
    (CONF_HOLD_STATE, "is input-only and cannot be held"),
)


@pytest.mark.parametrize(
    ("variant", "number", "setting", "error"),
    [
        pytest.param(
            variant, number, setting, error, id=f"{name}-gpio{number}-{setting}"
        )
        for variant, name, numbers in (
            (VARIANT_ESP32, "esp32", range(34, 40)),
            (VARIANT_ESP32S2, "s2", (46,)),
        )
        for number in numbers
        for setting, error in _INPUT_ONLY_SETTINGS
    ]
    + [
        pytest.param(
            VARIANT_ESP32,
            20,
            CONF_HOLD_STATE,
            "GPIO20 has no hold function",
            id="esp32-gpio20-hold_state",
        )
    ],
)
def test_input_only_gpio_rejects_unsupported_modes(
    set_core_config: SetCoreConfigCallable,
    variant: str,
    number: int,
    setting: str,
    error: str,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: variant})
    mode = {
        CONF_INPUT: True,
        CONF_OUTPUT: False,
        CONF_OPEN_DRAIN: False,
        CONF_PULLUP: False,
        CONF_PULLDOWN: False,
    }
    pin = {CONF_NUMBER: number, CONF_MODE: mode}
    if setting == CONF_HOLD_STATE:
        pin[setting] = True
    else:
        mode[setting] = True

    with pytest.raises(cv.Invalid, match=error):
        validate_supports(pin)


@pytest.mark.parametrize(
    ("variant", "number"),
    [
        pytest.param(VARIANT_ESP32C3, 18, id="c3-18"),
        pytest.param(VARIANT_ESP32C3, 19, id="c3-19"),
        pytest.param(VARIANT_ESP32C5, 13, id="c5-13"),
        pytest.param(VARIANT_ESP32C5, 14, id="c5-14"),
        pytest.param(VARIANT_ESP32C6, 12, id="c6-12"),
        pytest.param(VARIANT_ESP32C6, 13, id="c6-13"),
        pytest.param(VARIANT_ESP32C61, 12, id="c61-12"),
        pytest.param(VARIANT_ESP32C61, 13, id="c61-13"),
        pytest.param(VARIANT_ESP32H2, 26, id="h2-26"),
        pytest.param(VARIANT_ESP32H2, 27, id="h2-27"),
        pytest.param(VARIANT_ESP32H4, 13, id="h4-13"),
        pytest.param(VARIANT_ESP32H4, 14, id="h4-14"),
        pytest.param(VARIANT_ESP32H21, 17, id="h21-17"),
        pytest.param(VARIANT_ESP32H21, 18, id="h21-18"),
        pytest.param(VARIANT_ESP32P4, 24, id="p4-24"),
        pytest.param(VARIANT_ESP32P4, 25, id="p4-25"),
        pytest.param(VARIANT_ESP32S3, 19, id="s3-19"),
        pytest.param(VARIANT_ESP32S3, 20, id="s3-20"),
        pytest.param(VARIANT_ESP32S31, 33, id="s31-33"),
        pytest.param(VARIANT_ESP32S31, 34, id="s31-34"),
    ],
)
def test_usb_jtag_gpio_hold_state_warns(
    set_core_config: SetCoreConfigCallable,
    caplog: pytest.LogCaptureFixture,
    variant: str,
    number: int,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: variant})
    pin = {
        CONF_NUMBER: number,
        CONF_MODE: {
            CONF_INPUT: True,
            CONF_OUTPUT: False,
            CONF_OPEN_DRAIN: False,
        },
        CONF_HOLD_STATE: True,
    }

    with caplog.at_level(logging.WARNING):
        validate_supports(pin)

    assert (
        f"GPIO{number} cannot hold at low level during wakeup from deep sleep."
        in caplog.text
    )


_TLS_SERVER_OPTIONS = (
    "CONFIG_MBEDTLS_TLS_CLIENT_ONLY",
    "CONFIG_MBEDTLS_TLS_SERVER_AND_CLIENT",
)


@pytest.mark.parametrize(
    ("config_file", "server", "extras"),
    [
        pytest.param("mbedtls_tls_default.yaml", (True, False), False, id="default"),
        pytest.param("mbedtls_tls_opt_out.yaml", (None, None), None, id="opt_out"),
        pytest.param("mbedtls_tls_wifi_eap.yaml", (True, False), None, id="wifi_eap"),
    ],
)
def test_mbedtls_tls_trim_sdkconfig(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    server: tuple[bool | None, bool | None],
    extras: bool | None,
) -> None:
    """Client-only TLS and the unused-feature trims apply unless opted out or required."""
    generate_main(component_config_path(config_file))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert tuple(sdkconfig.get(name) for name in _TLS_SERVER_OPTIONS) == server
    assert {sdkconfig.get(name) for name in MBEDTLS_TLS_EXTRA_OPTIONS} == {extras}


_CCM_ECDSA_EXTRAS = {"CONFIG_MBEDTLS_CCM_C", "CONFIG_MBEDTLS_ECDSA_DETERMINISTIC"}


def test_mbedtls_tls_openthread_keeps_only_what_it_uses(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Nothing in the OpenThread config links TLS, so the stack is compiled out
    and no TLS role is written; the extras trim still runs because CCM and
    deterministic ECDSA are plain crypto, and OpenThread keeps those two."""
    generate_main(component_config_path("mbedtls_tls_openthread.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert _tls_compiled_out(sdkconfig)
    # require_mbedtls_ecp() keeps ECP for the SRP host key while TLS is off
    assert "CONFIG_MBEDTLS_ECP_C" not in sdkconfig
    assert tuple(sdkconfig.get(name) for name in _TLS_SERVER_OPTIONS) == (None, None)
    for name in MBEDTLS_TLS_EXTRA_OPTIONS:
        assert sdkconfig.get(name) is (None if name in _CCM_ECDSA_EXTRAS else False)


_CCM_EXTRAS = {"CONFIG_MBEDTLS_CCM_C"}


def test_mbedtls_tls_zigbee_keeps_only_what_it_uses(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Nothing in the Zigbee config links TLS, so the stack is compiled out and
    no role is written; the extras trim still runs and Zigbee keeps CCM."""
    generate_main(component_config_path("tls_zigbee_c6.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert _tls_compiled_out(sdkconfig)
    # esp-zigbee-sdk 2.1's dynamic link key exchange needs Curve25519
    assert sdkconfig.get("CONFIG_MBEDTLS_ECP_DP_CURVE25519_ENABLED") is True
    assert tuple(sdkconfig.get(name) for name in _TLS_SERVER_OPTIONS) == (None, None)
    for name in MBEDTLS_TLS_EXTRA_OPTIONS:
        assert sdkconfig.get(name) is (None if name in _CCM_EXTRAS else False)


def test_mbedtls_tls_opt_out_keeps_stack_and_trims_role(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """disable_mbedtls_tls: false keeps TLS with no requester; the client-only
    and extras trims then still apply."""
    generate_main(component_config_path("tls_keep_opt_out.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert "CONFIG_MBEDTLS_TLS_DISABLED" not in sdkconfig
    assert "CONFIG_MBEDTLS_ECP_C" not in sdkconfig
    assert sdkconfig.get("CONFIG_MBEDTLS_TLS_CLIENT_ONLY") is True
    assert sdkconfig.get("CONFIG_MBEDTLS_SSL_RENEGOTIATION") is False


def test_mbedtls_tls_user_sdkconfig_wins(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """A user-set TLS role member leaves the whole choice alone; other user values are kept."""
    generate_main(component_config_path("mbedtls_tls_user_sdkconfig.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig.get("CONFIG_MBEDTLS_TLS_CLIENT_ONLY") is None
    role = sdkconfig["CONFIG_MBEDTLS_TLS_SERVER_AND_CLIENT"]
    assert isinstance(role, RawSdkconfigValue) and role.value == "y"
    ccm = sdkconfig["CONFIG_MBEDTLS_CCM_C"]
    assert isinstance(ccm, RawSdkconfigValue) and ccm.value == "y"
    assert {
        sdkconfig.get(name)
        for name in MBEDTLS_TLS_EXTRA_OPTIONS
        if name != "CONFIG_MBEDTLS_CCM_C"
    } == {False}


def test_mbedtls_tls_openthread_requires_server_and_extras(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """The Border Router needs TLS/DTLS server support and OpenThread crypto extras."""
    generate_main(component_config_path("mbedtls_tls_openthread_border_router.yaml"))
    mbedtls = CORE.data[KEY_ESP32][KEY_MBEDTLS_SDKCONFIG]
    assert mbedtls.tls_required is True
    assert mbedtls.tls_server_required is True
    assert mbedtls.tls_extras_required == _CCM_ECDSA_EXTRAS


def test_mbedtls_tls_zigbee_requires_extras(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """The Zigbee hooks mark the CCM as required."""
    generate_main(component_config_path("tls_zigbee_c6.yaml"))
    mbedtls = CORE.data[KEY_ESP32][KEY_MBEDTLS_SDKCONFIG]
    assert mbedtls.tls_extras_required == _CCM_EXTRAS


_VASPRINTF_STUB_FLAGS = {"-Wl,--wrap=vasprintf", "-Wl,--undefined=__wrap_vasprintf"}


@pytest.mark.parametrize(
    ("config_file", "expected"),
    [
        pytest.param("vasprintf_stub_c6.yaml", True, id="c6"),
        pytest.param("vasprintf_stub_c6_full_printf.yaml", False, id="c6_full_printf"),
        pytest.param("exclusion_reincludes.yaml", False, id="esp32"),
    ],
)
def test_vasprintf_stub_only_on_rom_vsnprintf_variants(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    expected: bool,
) -> None:
    """The vasprintf wrap is emitted only where the ROM lacks vasprintf but has vsnprintf."""
    generate_main(component_config_path(config_file))
    assert (CORE.build_flags >= _VASPRINTF_STUB_FLAGS) is expected
    defines = {define.name for define in CORE.defines}
    assert ("USE_ESP32_VASPRINTF_STUB" in defines) is expected


_TZSET_STUB_FLAGS = {
    "-Wl,--wrap=_tzset_unlocked",
    "-Wl,--undefined=__wrap__tzset_unlocked",
}


@pytest.mark.parametrize(
    ("config_file", "expected"),
    [
        pytest.param("tzset_stub_idf6.yaml", True, id="idf6"),
        pytest.param("tzset_stub_idf5.yaml", False, id="idf5"),
    ],
)
def test_tzset_stub_only_with_picolibc(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    expected: bool,
) -> None:
    """The _tzset_unlocked wrap is emitted only on ESP-IDF 6, whose picolibc it targets."""
    generate_main(component_config_path(config_file))
    assert (CORE.build_flags >= _TZSET_STUB_FLAGS) is expected


@pytest.mark.parametrize(
    ("fixture", "expected"),
    [
        ("nvs_cache_psram_guaranteed.yaml", True),
        ("nvs_cache_psram_explicit.yaml", True),
        ("nvs_cache_psram_not_guaranteed.yaml", None),
        ("nvs_cache_psram_disabled.yaml", None),
        # the encryption keys must stay in internal RAM, whichever way encryption is enabled
        ("nvs_cache_psram_encrypted.yaml", None),
        ("nvs_cache_psram_encrypted_sdkconfig.yaml", None),
    ],
)
def test_nvs_cache_in_psram_sdkconfig(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    fixture: str,
    expected: bool | None,
) -> None:
    """The NVS cache moves to PSRAM only with guaranteed PSRAM, the option not off and no NVS encryption."""
    generate_main(component_config_path(fixture))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig.get("CONFIG_NVS_ALLOCATE_CACHE_IN_SPIRAM") is expected


def test_nvs_cache_in_psram_user_sdkconfig_wins(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """A raw sdkconfig_options value for the NVS cache option is left alone."""
    generate_main(component_config_path("nvs_cache_psram_user_off.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig["CONFIG_NVS_ALLOCATE_CACHE_IN_SPIRAM"] == RawSdkconfigValue("n")


@pytest.mark.parametrize(
    ("full_config", "error_match"),
    [
        pytest.param(
            {CONF_ESPHOME: {}, "psram": {"disabled": False, "ignore_not_found": True}},
            r"'nvs_cache_in_psram' requires PSRAM with 'ignore_not_found: false'",
            id="nvs_cache_in_psram_needs_guaranteed_psram",
        ),
        pytest.param(
            {CONF_ESPHOME: {}},
            r"'nvs_cache_in_psram' requires PSRAM with 'ignore_not_found: false'",
            id="nvs_cache_in_psram_needs_psram",
        ),
    ],
)
def test_nvs_cache_in_psram_explicit_true_errors(
    full_config: dict, error_match: str, set_core_config: SetCoreConfigCallable
) -> None:
    """An explicit nvs_cache_in_psram: true that cannot apply is a config error, not a silent no-op."""
    set_core_config(PlatformFramework.ESP32_IDF, full_config=full_config)
    from esphome.components.esp32 import CONFIG_SCHEMA, FINAL_VALIDATE_SCHEMA

    config = {
        "variant": "esp32s3",
        "framework": {"type": "esp-idf", "advanced": {"nvs_cache_in_psram": True}},
    }
    with pytest.raises(cv.Invalid, match=error_match):
        FINAL_VALIDATE_SCHEMA(CONFIG_SCHEMA(config))


@pytest.mark.parametrize(
    ("sdkconfig_options", "error_match"),
    [
        pytest.param(
            {"CONFIG_SPIRAM_XIP_FROM_PSRAM": "n"},
            r"'execute_from_psram' cannot be used with the sdkconfig option 'CONFIG_SPIRAM_XIP_FROM_PSRAM: n'",
            id="raw_override_turns_xip_off",
        ),
        pytest.param({}, None, id="no_raw_override"),
        pytest.param(
            {"CONFIG_SPIRAM_XIP_FROM_PSRAM": "y"}, None, id="raw_override_agrees"
        ),
    ],
)
def test_execute_from_psram_raw_xip_override(
    sdkconfig_options: dict[str, str],
    error_match: str | None,
    set_core_config: SetCoreConfigCallable,
) -> None:
    """A raw CONFIG_SPIRAM_XIP_FROM_PSRAM: n would silently win over execute_from_psram."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={CONF_ESPHOME: {}, "psram": {"disabled": False}},
    )
    from esphome.components.esp32 import CONFIG_SCHEMA, FINAL_VALIDATE_SCHEMA

    config = CONFIG_SCHEMA(
        {
            "variant": "esp32p4",
            "framework": {
                "type": "esp-idf",
                "advanced": {"execute_from_psram": True},
                "sdkconfig_options": sdkconfig_options,
            },
        }
    )
    if error_match is None:
        FINAL_VALIDATE_SCHEMA(config)
    else:
        with pytest.raises(cv.Invalid, match=error_match):
            FINAL_VALIDATE_SCHEMA(config)


def test_nvs_cache_in_psram_explicit_true_rejects_encryption(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={
            CONF_ESPHOME: {},
            "psram": {"disabled": False, "ignore_not_found": False},
        },
    )
    from esphome.components.esp32 import CONFIG_SCHEMA, FINAL_VALIDATE_SCHEMA

    config = {
        "variant": "esp32s3",
        "framework": {
            "type": "esp-idf",
            "advanced": {"nvs_cache_in_psram": True, "nvs_encryption": {"key_id": 0}},
        },
    }
    with pytest.raises(cv.Invalid, match="cannot be used with NVS encryption"):
        FINAL_VALIDATE_SCHEMA(CONFIG_SCHEMA(config))


def test_nvs_cache_in_psram_default_with_encryption_is_quiet(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Encryption on a board that never mentioned the option must not warn about it."""
    with caplog.at_level(logging.WARNING):
        generate_main(component_config_path("nvs_cache_psram_encrypted.yaml"))
    assert "nvs_cache_in_psram" not in caplog.text


@pytest.mark.asyncio
async def test_nvs_cache_in_psram_explicit_request_warns_when_encrypted(
    set_core_config: SetCoreConfigCallable, caplog: pytest.LogCaptureFixture
) -> None:
    """An explicit request dropped for NVS encryption enabled elsewhere logs a warning."""
    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_SDKCONFIG_OPTIONS: {}}
    )
    from esphome.components.esp32 import (
        _apply_nvs_cache_in_psram,
        add_idf_sdkconfig_option,
    )

    add_idf_sdkconfig_option("CONFIG_NVS_ENCRYPTION", True)
    with caplog.at_level(logging.WARNING):
        await _apply_nvs_cache_in_psram(True)
    assert "nvs_cache_in_psram ignored" in caplog.text
    assert (
        "CONFIG_NVS_ALLOCATE_CACHE_IN_SPIRAM"
        not in CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    )


def test_nvs_cache_in_psram_explicit_true_on_valid_board_is_quiet(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """An explicit true that applies sets the option and warns about nothing."""
    with caplog.at_level(logging.WARNING):
        generate_main(component_config_path("nvs_cache_psram_explicit.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig.get("CONFIG_NVS_ALLOCATE_CACHE_IN_SPIRAM") is True
    assert "nvs_cache_in_psram" not in caplog.text


def test_allow_insecure_tls_only_switches_the_flags_on(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """A component that verifies certificates must not undo another one's request."""
    set_core_config(PlatformFramework.ESP32_IDF)
    CORE.data[KEY_ESP32] = {KEY_SDKCONFIG_OPTIONS: {}}

    allow_insecure_tls()
    # A second caller, or a verifying component that no longer touches the flags, leaves them on
    allow_insecure_tls()

    assert CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS] == {
        "CONFIG_ESP_TLS_INSECURE": True,
        "CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY": True,
    }


@pytest.mark.parametrize(
    ("platform_framework", "idf", "ok"),
    [
        (PlatformFramework.ESP32_IDF, cv.Version(5, 5, 3), True),
        (PlatformFramework.ESP32_IDF, cv.Version(5, 5, 2), False),
        (PlatformFramework.ESP32_ARDUINO, cv.Version(5, 5, 3), True),
        (PlatformFramework.ESP32_ARDUINO, cv.Version(5, 5, 2), False),
    ],
)
def test_require_idf_version_compares_the_idf_underneath(
    set_core_config: SetCoreConfigCallable,
    platform_framework: PlatformFramework,
    idf: cv.Version,
    ok: bool,
) -> None:
    set_core_config(
        platform_framework,
        platform_data={
            KEY_BOARD: "esp32dev",
            KEY_VARIANT: VARIANT_ESP32,
            KEY_IDF_VERSION: idf,
        },
    )
    validator = require_idf_version(cv.Version(5, 5, 3), "The thing")
    if ok:
        assert validator("x") == "x"
    else:
        with pytest.raises(
            cv.Invalid, match="The thing requires ESP-IDF 5.5.3 or newer, got 5.5.2"
        ):
            validator("x")


def test_require_idf_version_rejects_other_platforms(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP8266_ARDUINO)
    with pytest.raises(cv.Invalid, match="only available on"):
        require_idf_version(cv.Version(5, 5, 3))("x")


@pytest.mark.parametrize(
    ("config_name", "timeout"),
    [("watchdog_disabled", None), ("watchdog_default", 22), ("watchdog_custom", 22)],
)
def test_raised_task_wdt_reaches_sdkconfig(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    monkeypatch: pytest.MonkeyPatch,
    config_name: str,
    timeout: int | None,
) -> None:
    """A raise during final validation is the timeout the firmware is built with."""
    from esphome.components import esp32

    final_validate = esp32.FINAL_VALIDATE_SCHEMA

    def raise_then_validate(config: ConfigType) -> ConfigType:
        esp32.raise_task_wdt_timeout_ms(21250)
        return final_validate(config)

    monkeypatch.setattr(esp32, "FINAL_VALIDATE_SCHEMA", raise_then_validate)
    generate_main(component_config_path(f"{config_name}.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig.get("CONFIG_ESP_TASK_WDT_TIMEOUT_S") == timeout


@pytest.mark.parametrize(
    ("config_name", "timeout"),
    [("watchdog_disabled", None), ("watchdog_default", 5), ("watchdog_custom", 10)],
)
def test_task_watchdog_sdkconfig_and_define(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_name: str,
    timeout: int | None,
) -> None:
    """watchdog_timeout: 0s turns the task watchdog off; any other value configures it."""
    generate_main(component_config_path(f"{config_name}.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    defines = {define.name for define in CORE.defines}
    assert sdkconfig["CONFIG_ESP_TASK_WDT_INIT"] is (timeout is not None)
    assert ("USE_ESP32_TASK_WDT" in defines) is (timeout is not None)
    if timeout is None:
        assert "CONFIG_ESP_TASK_WDT_TIMEOUT_S" not in sdkconfig
        return
    assert sdkconfig["CONFIG_ESP_TASK_WDT_TIMEOUT_S"] == timeout
    assert sdkconfig["CONFIG_ESP_TASK_WDT_PANIC"] is True
    assert sdkconfig["CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0"] is False
    assert sdkconfig["CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1"] is False


_UNUSED_IDF_FEATURES_OFF = {
    "CONFIG_ESP_WIFI_SOFTAP_SAE_SUPPORT": False,
    "CONFIG_ESP_TLS_USE_DS_PERIPHERAL": False,
}


@pytest.mark.parametrize(
    ("framework", "preset", "expected"),
    [
        pytest.param(
            PlatformFramework.ESP32_IDF, {}, _UNUSED_IDF_FEATURES_OFF, id="idf"
        ),
        pytest.param(PlatformFramework.ESP32_ARDUINO, {}, {}, id="arduino_skipped"),
        pytest.param(
            PlatformFramework.ESP32_IDF,
            {"CONFIG_ESP_TLS_USE_DS_PERIPHERAL": RawSdkconfigValue("y")},
            {
                **_UNUSED_IDF_FEATURES_OFF,
                "CONFIG_ESP_TLS_USE_DS_PERIPHERAL": RawSdkconfigValue("y"),
            },
            id="user_value_wins",
        ),
    ],
)
def test_reconcile_unused_idf_features(
    set_core_config: SetCoreConfigCallable,
    framework: PlatformFramework,
    preset: dict[str, Any],
    expected: dict[str, Any],
) -> None:
    """Unused ESP-IDF features default off on ESP-IDF builds; user values win."""
    set_core_config(framework)
    CORE.data[KEY_ESP32] = {KEY_SDKCONFIG_OPTIONS: dict(preset)}

    asyncio.run(_reconcile_unused_idf_features())

    assert CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS] == expected


@pytest.mark.parametrize(
    ("advanced", "expected"),
    [
        pytest.param({"execute_from_psram": True}, True, id="enabled"),
        pytest.param({"execute_from_psram": False}, False, id="disabled"),
        pytest.param({}, False, id="omitted"),
    ],
)
def test_execute_from_psram_helper(
    advanced: dict[str, bool],
    expected: bool,
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Recorded while the esp32 config is validated, so final validation and code generation can read it."""
    set_core_config(PlatformFramework.ESP32_IDF)
    from esphome.components.esp32 import CONFIG_SCHEMA, execute_from_psram

    CONFIG_SCHEMA(
        {"variant": "esp32p4", "framework": {"type": "esp-idf", "advanced": advanced}}
    )
    assert execute_from_psram() is expected


@pytest.mark.parametrize(
    ("options", "expected"),
    [
        pytest.param({"CONFIG_FOO": "y"}, True, id="y"),
        pytest.param({"CONFIG_FOO": "Y"}, True, id="upper_y"),
        pytest.param({"CONFIG_FOO": "n"}, False, id="n"),
        pytest.param({}, None, id="unset"),
        pytest.param({"CONFIG_FOO": "yes"}, None, id="not_y_or_n"),
    ],
)
def test_user_sdkconfig_bool(
    options: dict[str, str],
    expected: bool | None,
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Other components read the user's bool sdkconfig_options through this in final validation."""
    set_core_config(PlatformFramework.ESP32_IDF)
    from esphome import final_validate as fv
    from esphome.components.esp32 import CONFIG_SCHEMA, DOMAIN, user_sdkconfig_bool

    config = CONFIG_SCHEMA(
        {
            "variant": "esp32p4",
            "framework": {"type": "esp-idf", "sdkconfig_options": options},
        }
    )
    fv.full_config.set({DOMAIN: config})
    assert user_sdkconfig_bool("CONFIG_FOO") is expected


def test_execute_from_psram_rejects_disabled_psram(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """A disabled psram never enables CONFIG_SPIRAM, so XIP would silently stay off."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={CONF_ESPHOME: {}, "psram": {"disabled": True}},
    )
    from esphome.components.esp32 import CONFIG_SCHEMA, FINAL_VALIDATE_SCHEMA

    config = CONFIG_SCHEMA(
        {
            "variant": "esp32p4",
            "framework": {"type": "esp-idf", "advanced": {"execute_from_psram": True}},
        }
    )
    with pytest.raises(
        cv.Invalid, match="requires PSRAM to be enabled; remove .disabled: true."
    ):
        FINAL_VALIDATE_SCHEMA(config)


def test_idf_private_headers_cmake() -> None:
    """The source moves to its own object library with the component's include dirs and its define."""
    cmake = idf_private_headers_cmake("bt", "x/y.c", "USE_X_HEADERS")
    assert "idf_component_get_property(esphome_idf_lib bt COMPONENT_LIB)" in cmake
    assert (
        'add_library(esphome_x_y_c OBJECT "${CMAKE_CURRENT_SOURCE_DIR}/esphome/components/x/y.c")'
        in cmake
    )
    assert '"$<TARGET_PROPERTY:${esphome_idf_lib},INCLUDE_DIRECTORIES>"' in cmake
    assert "USE_X_HEADERS)" in cmake
    assert r'EXCLUDE REGEX "/esphome/components/x/y\\.c$"' in cmake


_TRIMMED_STACKS = {
    "CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE": 1792,
    "CONFIG_LWIP_TCPIP_TASK_STACK_SIZE": 2560,
    "CONFIG_ESP_TIMER_TASK_STACK_SIZE": 3072,
}


@pytest.mark.parametrize(
    ("idf", "preset", "expected"),
    [
        pytest.param(_IDF61, {}, _TRIMMED_STACKS, id="picolibc_trimmed"),
        pytest.param(_IDF5, {}, {}, id="idf5_newlib_untouched"),
        pytest.param(
            _IDF61,
            {"CONFIG_LIBC_NEWLIB": RawSdkconfigValue("y")},
            {"CONFIG_LIBC_NEWLIB": RawSdkconfigValue("y")},
            id="newlib_chosen_untouched",
        ),
        pytest.param(
            _IDF61,
            {"CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE": 4096},
            _TRIMMED_STACKS | {"CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE": 4096},
            id="size_already_set_kept",
        ),
    ],
)
def test_trim_picolibc_task_stacks(
    idf: cv.Version, preset: dict[str, Any], expected: dict[str, Any]
) -> None:
    """Picolibc builds drop IDF's 512 B newlib printf allowance; set sizes win."""
    CORE.data[KEY_ESP32] = {
        KEY_IDF_VERSION: idf,
        KEY_LIBC_NEWLIB: "CONFIG_LIBC_NEWLIB" in preset,
        KEY_SDKCONFIG_OPTIONS: dict(preset),
    }

    _trim_picolibc_task_stacks()

    assert CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS] == expected


@pytest.mark.parametrize(
    ("idf", "newlib", "expected"),
    [
        pytest.param(_IDF61, False, True, id="idf6_default"),
        pytest.param(_IDF61, True, False, id="idf6_newlib"),
        pytest.param(_IDF5, False, False, id="idf5"),
    ],
)
def test_uses_picolibc(idf: cv.Version, newlib: bool, expected: bool) -> None:
    """IDF 6 links picolibc unless newlib is chosen; IDF 5 is always newlib."""
    CORE.data[KEY_ESP32] = {KEY_IDF_VERSION: idf, KEY_LIBC_NEWLIB: newlib}

    assert uses_picolibc() is expected


@pytest.mark.parametrize(
    ("variant", "newlib", "expected"),
    [
        pytest.param(VARIANT_ESP32C3, False, True, id="riscv"),
        pytest.param(VARIANT_ESP32C3, True, False, id="riscv_newlib"),
        pytest.param(VARIANT_ESP32S3, False, False, id="xtensa"),
    ],
)
def test_uses_riscv_picolibc(variant: str, newlib: bool, expected: bool) -> None:
    """Only a RISC-V chip on picolibc gets the smaller task stacks."""
    CORE.data[KEY_ESP32] = {
        KEY_IDF_VERSION: _IDF61,
        KEY_LIBC_NEWLIB: newlib,
        KEY_VARIANT: variant,
    }

    assert uses_riscv_picolibc() is expected


def test_xtensa_variants() -> None:
    """Only the ESP32, S2 and S3 are Xtensa; every other variant is RISC-V."""
    assert {VARIANT_ESP32, VARIANT_ESP32S2, VARIANT_ESP32S3} == XTENSA_VARIANTS


@pytest.mark.parametrize(
    ("config", "expected"),
    [
        pytest.param({"variant": VARIANT_ESP32P4}, False, id="p4-default"),
        pytest.param(
            {"variant": VARIANT_ESP32P4, "engineering_sample": True},
            True,
            id="p4-option",
        ),
        pytest.param({"board": "esp32-p4-evboard"}, True, id="es-board"),
        pytest.param({"board": "esp32-p4_r3"}, False, id="rev3-board"),
        pytest.param({"variant": VARIANT_ESP32}, False, id="esp32"),
    ],
)
def test_is_engineering_sample(
    set_core_config: SetCoreConfigCallable, config: ConfigType, expected: bool
) -> None:
    """The flag follows the option, or the board's default when the option is unset."""
    set_core_config(PlatformFramework.ESP32_IDF)
    from esphome.components.esp32 import CONFIG_SCHEMA, is_engineering_sample

    CONFIG_SCHEMA(config)

    assert is_engineering_sample() is expected
