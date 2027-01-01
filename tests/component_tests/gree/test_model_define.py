"""GREE code paths are compiled in only for configs that use them."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE


@pytest.mark.parametrize(
    ("config", "define"),
    [
        ("yaw1f.yaml", "USE_GREE_YAW1F"),
        ("yag1fb3.yaml", "USE_GREE_YAG1FB3"),
        ("yag1fb3.yaml", "USE_GREE_YAA1FB8_FAMILY"),
        ("yaa1fb8_ifeel.yaml", "USE_GREE_YAA1FB8_FAMILY"),
    ],
)
def test_model_emits_its_define(
    generate_main: Callable[[Path], str],
    component_config_path: Callable[[str], Path],
    config: str,
    define: str,
) -> None:
    generate_main(component_config_path(config))
    assert define in {emitted.name for emitted in CORE.defines}


@pytest.mark.parametrize(
    "define",
    [
        "USE_GREE_YAW1F",
        "USE_GREE_YAG1FB3",
        "USE_GREE_YAA1FB8_FAMILY",
        "USE_GREE_IFEEL",
        "USE_GREE_TRANSMIT_DEBOUNCE",
    ],
)
def test_other_models_leave_the_define_out(
    generate_main: Callable[[Path], str],
    component_config_path: Callable[[str], Path],
    define: str,
) -> None:
    generate_main(component_config_path("yan.yaml"))
    assert define not in {emitted.name for emitted in CORE.defines}


def test_receiver_and_switch_defines_follow_the_config(
    generate_main: Callable[[Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("yx1ff_switch.yaml"))
    defines = {define.name for define in CORE.defines}
    assert {"USE_GREE_RECEIVER", "USE_GREE_FEATURE_SWITCH"} <= defines
    # YX1FF receives the light state over IR, so the switch never restores its own
    assert (
        "yx1ff_light->set_restore_mode(switch_::SWITCH_RESTORE_DISABLED);" in main_cpp
    )


def test_transmit_only_config_leaves_the_receiver_out(
    generate_main: Callable[[Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    generate_main(component_config_path("yan.yaml"))
    defines = {define.name for define in CORE.defines}
    assert "USE_GREE_RECEIVER" not in defines
    assert "USE_GREE_FEATURE_SWITCH" not in defines


def test_transmit_debounce_emits_define_and_setter(
    generate_main: Callable[[Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("transmit_debounce.yaml"))
    assert "USE_GREE_TRANSMIT_DEBOUNCE" in {define.name for define in CORE.defines}
    assert "set_transmit_debounce(true);" in main_cpp
