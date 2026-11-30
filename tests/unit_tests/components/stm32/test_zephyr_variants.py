"""Tests for the STM32 Zephyr variants."""

import pytest

from esphome.components.stm32.zephyr_variants import (
    VARIANT_MODULES,
    stm32_family,
    stm32c5,
)
from esphome.components.zephyr import (
    framework,
    zephyr_data,
    zephyr_framework_type,
    zephyr_variant_family_name,
    zephyr_variant_name,
)
from esphome.components.zephyr.const import KEY_BOOTLOADER, KEY_PRJ_CONF
import esphome.config_validation as cv
from esphome.const import CONF_BOARD, CONF_FRAMEWORK, KEY_CORE, KEY_FRAMEWORK_VERSION
from esphome.core import CORE


@pytest.fixture(autouse=True)
def installs(monkeypatch: pytest.MonkeyPatch) -> list[tuple[frozenset[str], str]]:
    """Clean core data, and the workspace and toolchain installs config_schema asks for."""
    CORE.data[KEY_CORE] = {}
    calls: list[tuple[frozenset[str], str]] = []
    monkeypatch.setattr(
        framework,
        "install_workspace_and_toolchain",
        lambda projects, toolchain: calls.append((projects, toolchain)),
    )
    return calls


def _prj_conf() -> dict[str, bool]:
    return {
        name.removeprefix("CONFIG_"): value
        for name, (value, _) in zephyr_data()[KEY_PRJ_CONF][""].items()
    }


def test_config_schema_defaults_to_the_largest_nucleo() -> None:
    config = stm32c5.config_schema({CONF_FRAMEWORK: {}})

    assert config[CONF_BOARD] == "nucleo_c5a3zg"
    assert zephyr_data()[CONF_BOARD] == "nucleo_c5a3zg"
    assert zephyr_data()[KEY_BOOTLOADER] == ""
    assert zephyr_variant_name() == "STM32C5"
    assert zephyr_variant_family_name() == "stm32"
    assert zephyr_framework_type() == "zephyr"
    assert CORE.data[KEY_CORE][KEY_FRAMEWORK_VERSION] == cv.Version(4, 5, 0)


def test_config_schema_installs_the_stm32_hal_and_arm_toolchain(
    installs: list[tuple[frozenset[str], str]],
) -> None:
    stm32c5.config_schema({CONF_FRAMEWORK: {}})

    assert installs == [(frozenset({"hal_stm32"}), "arm-zephyr-eabi")]


def test_config_schema_keeps_the_board() -> None:
    config = stm32c5.config_schema({CONF_BOARD: "xiao_stm32c5", CONF_FRAMEWORK: {}})

    assert config[CONF_BOARD] == "xiao_stm32c5"
    assert zephyr_data()[CONF_BOARD] == "xiao_stm32c5"


def test_to_code() -> None:
    stm32c5.config_schema({CONF_FRAMEWORK: {}})

    stm32c5.to_code({CONF_BOARD: "nucleo_c5a3zg"})

    defines = {define.name: str(define.value) for define in CORE.defines}
    assert defines["ESPHOME_BOARD"] == '"nucleo_c5a3zg"'
    assert defines["ESPHOME_VARIANT"] == '"STM32C5"'
    assert "ESPHOME_THREAD_MULTI_ATOMICS" in defines
    assert _prj_conf()["REBOOT"] is True
    assert _prj_conf()["SETTINGS"] is True


def test_family_to_code() -> None:
    stm32c5.config_schema({CONF_FRAMEWORK: {}})

    stm32_family.to_code({})

    assert _prj_conf()["CPP"] is True
    assert _prj_conf()["REQUIRES_FULL_LIBCPP"] is True
    assert _prj_conf()["FPU"] is True


def test_every_family_names_its_vendor_hals() -> None:
    for module in VARIANT_MODULES.values():
        hals = module.VARIANT.family_module.ADDITIONAL_FRAMEWORK_PROJECTS
        assert hals
        assert all(h.startswith("hal_") for h in hals)
