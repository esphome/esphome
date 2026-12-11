"""Tests for the packet_transport component codegen."""

from collections.abc import Callable
import hashlib
from pathlib import Path
import re

import pytest

# Words of sha256("their key goes here") as firmware before the word arrays read the byte key:
# a uint8_t[32] cast to uint32_t *, so each word is 4 digest bytes, little endian.
THEIR_KEY_WORDS = [
    2093142212,
    2159142153,
    2557866194,
    3453409919,
    425258197,
    4166035804,
    255837879,
    320812386,
]


@pytest.fixture
def main_cpp(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> str:
    return generate_main(component_config_path("packet_transport_providers.yaml"))


def _capacity(main_cpp: str, setter: str) -> int:
    match = re.search(rf"transport_udp->{setter}\(std::span<.*?, (\d+)\)\);", main_cpp)
    assert match is not None, setter
    return int(match.group(1))


def _key_words(main_cpp: str, name: str) -> list[int]:
    match = re.search(
        rf"static constexpr uint32_t {name}\[\] PROGMEM = \{{([^}}]*)\}};", main_cpp
    )
    assert match is not None, name
    return [int(word.strip().removesuffix("UL")) for word in match.group(1).split(",")]


def _legacy_key_words(key: str) -> list[int]:
    digest = hashlib.sha256(key.encode()).digest()
    return [int.from_bytes(digest[i : i + 4], "little") for i in range(0, 32, 4)]


def test_storage_is_sized_from_the_config(main_cpp: str) -> None:
    """Providers are counted once each, remote entities per type; status sensors take no remote slot."""
    assert _capacity(main_cpp, "set_provider_storage") == 2
    assert _capacity(main_cpp, "set_remote_sensor_storage") == 2
    assert _capacity(main_cpp, "set_remote_binary_sensor_storage") == 3


@pytest.mark.parametrize(
    ("setter", "registrations"),
    [
        (
            "set_provider_storage",
            ("add_provider(", "set_provider_encryption(", "add_remote_sensor("),
        ),
        ("set_remote_sensor_storage", ("add_remote_sensor(",)),
        ("set_remote_binary_sensor_storage", ("add_remote_binary_sensor(",)),
    ],
)
def test_storage_is_set_before_registrations(
    main_cpp: str, setter: str, registrations: tuple[str, ...]
) -> None:
    storage = main_cpp.index(f"transport_udp->{setter}(")
    for registration in registrations:
        assert storage < main_cpp.index(f"transport_udp->{registration}"), registration


@pytest.mark.parametrize(
    ("array", "key"),
    [
        ("transport_udp_provider0_key", "their key goes here"),
        ("transport_udp_own_key", "our key goes here"),
    ],
)
def test_key_words_match_the_legacy_byte_key(
    main_cpp: str, array: str, key: str
) -> None:
    """Firmware built before and after the change must keep talking to each other."""
    assert _key_words(main_cpp, array) == _legacy_key_words(key)


def test_known_key_words(main_cpp: str) -> None:
    assert _key_words(main_cpp, "transport_udp_provider0_key") == THEIR_KEY_WORDS
