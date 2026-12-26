"""buffer_size sizes the static pulse ring, and is a floor for the RMT ring."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components import remote_receiver
from esphome.components.esp8266 import gpio as esp8266_gpio  # noqa: F401  registers the pin schema
from esphome.config_validation import Invalid
from esphome.const import PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable


@pytest.mark.parametrize(
    ("config", "buffer"),
    [
        # The original ESP32 puts the RMT ring in the word-only heap
        (
            "receiver_buffer_size.yaml",
            "esphome::word_only_alloc<uint32_t>(500)",
        ),
        ("receiver_esp32_s3.yaml", "remote_receiver__rcvr_buffer__pstorage"),
    ],
)
def test_explicit_buffer_size_is_passed_through(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config: str,
    buffer: str,
) -> None:
    main_cpp = generate_main(component_config_path(config))
    words = 500  # buffer_size 2000 is above two 780-byte slots
    assert f"rcvr->set_buffer({buffer}, {words});" in main_cpp
    assert ("word_only_alloc" in main_cpp) == buffer.startswith(
        "esphome::word_only_alloc"
    )


@pytest.mark.parametrize(
    "target", ["esp8266", "rp2", "bk72xx", "rtl87xx", "ln882x", "esp32_c2", "esp32_c61"]
)
def test_pulse_ring_default_holds_1000_pulses(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    target: str,
) -> None:
    main_cpp = generate_main(component_config_path(f"receiver_{target}.yaml"))
    assert "static int32_t remote_receiver__rcvr_buffer__pstorage[1000];" in main_cpp
    assert "rcvr->set_buffer(remote_receiver__rcvr_buffer__pstorage);" in main_cpp


@pytest.mark.parametrize(
    ("value", "expected"),
    [("64b", 64), ("65b", 65), ("65535b", 65535)],
)
def test_buffer_size_range(
    set_core_config: SetCoreConfigCallable, value: str, expected: int
) -> None:
    set_core_config(PlatformFramework.ESP8266_ARDUINO)
    config = {"pin": "GPIO4", "buffer_size": value}
    assert remote_receiver.CONFIG_SCHEMA(config)["buffer_size"] == expected


@pytest.mark.parametrize("value", ["32b", "65536b"])
def test_buffer_size_out_of_range(
    set_core_config: SetCoreConfigCallable, value: str
) -> None:
    set_core_config(PlatformFramework.ESP8266_ARDUINO)
    with pytest.raises(Invalid):
        remote_receiver.CONFIG_SCHEMA({"pin": "GPIO4", "buffer_size": value})


@pytest.mark.parametrize(
    ("receive_symbols", "buffer_size", "words"),
    [(192, 0, 780), (192, 2000, 500), (192, 1000, 390), (64, 0, 268)],
)
def test_rmt_buffer_words(receive_symbols: int, buffer_size: int, words: int) -> None:
    assert remote_receiver.rmt_buffer_words(receive_symbols, buffer_size) == words
